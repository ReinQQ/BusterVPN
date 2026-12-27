use std::path::{Path, PathBuf};
use std::process::{ExitStatus, Stdio};
use std::sync::{Arc, Mutex as StdMutex};
use tokio::io::{AsyncRead, BufReader};
use crate::ipc::{read_bounded_line, BoundedReadError};
use tokio::process::{Child, Command};
use tokio::sync::mpsc::Sender;
use windows::Win32::Foundation::HANDLE;
use windows::Win32::System::Threading::CREATE_NO_WINDOW;
use crate::error::WindowsError;
use crate::job_object::SafeJobObject;
use crate::log::{LogLine, LogStream};

use buster_core::{assets::ADBLOCK_SRS, services::CORE_COMPONENTS};

const LEGACY_RUNTIME_FILES: [&str; 4] = [
    "hysteria.exe",
    "geoip.dat",
    "geosite.dat",
    "hysteria_config.yaml",
];

const MAX_STDERR_LINES: usize = 50;
const MAX_CORE_LINE: usize = 16 * 1024;

async fn pump(
    pipe: impl AsyncRead + Unpin,
    stream: LogStream,
    sender: Sender<LogLine>,
    stderr: Option<Arc<StdMutex<Vec<String>>>>,
) {
    let mut reader = BufReader::new(pipe);
    loop {
        let line = match read_bounded_line(&mut reader, MAX_CORE_LINE).await {
            Ok(Some(line)) => line,
            Ok(None) => break,
            Err(BoundedReadError::InvalidUtf8(e)) => String::from_utf8_lossy(e.as_bytes()).into_owned(),
            Err(BoundedReadError::Oversized { .. }) => {
                // Discard the rest in bounded chunks without exposing fragments of credentials.
                loop {
                    match read_bounded_line(&mut reader, MAX_CORE_LINE).await {
                        Err(BoundedReadError::Oversized { .. }) => continue,
                        Err(BoundedReadError::Io(e)) => {
                            tracing::warn!(?stream, "Core pipe discard failed: {e}");
                            return;
                        }
                        _ => break,
                    }
                }
                "[oversized core log record omitted]".into()
            }
            Err(e) => {
                tracing::warn!(?stream, "Core pipe read failed: {e}");
                break;
            }
        };
        if let Some(buffer) = &stderr {
            if let Ok(mut tail) = buffer.lock() {
                if tail.len() >= MAX_STDERR_LINES {
                    tail.remove(0);
                }
                tail.push(line.clone());
            }
        }
        // Keep draining even when the session consumer has already gone away.
        if !sender.is_closed() {
            let _ = sender.send(LogLine::classify(line, stream)).await;
        }
    }
}

/// Synchronizes core executables and routing databases into `runtime_dir`,
/// checking shared asset paths before caller-supplied fallbacks,
/// while purging legacy files (never deleting `xray.exe`).
pub fn sync_runtime_assets(
    runtime_dir: &Path,
    extra_search_dirs: &[PathBuf],
) -> Result<(), WindowsError> {
    std::fs::create_dir_all(runtime_dir)?;

    let mut search_dirs = buster_core::assets::cores_search_dirs();
    search_dirs.extend_from_slice(extra_search_dirs);
    sync_from_directories(runtime_dir, &search_dirs)
}

fn sync_from_directories(runtime_dir: &Path, search_dirs: &[PathBuf]) -> Result<(), WindowsError> {
    for asset in CORE_COMPONENTS.iter().copied().chain([ADBLOCK_SRS]) {
        let dst = runtime_dir.join(asset);
        for cand in search_dirs {
            let src = cand.join(asset);
            if src == dst
                || !src.try_exists().map_err(|e| {
                    std::io::Error::new(e.kind(), format!("Inspect {}: {e}", src.display()))
                })?
            {
                continue;
            }
            buster_core::services::UpdaterService::sync_asset(&src, &dst)
                .map_err(|e| std::io::Error::other(format!("{e:#}")))?;
            break;
        }
    }

    for legacy in LEGACY_RUNTIME_FILES {
        let legacy_file = runtime_dir.join(legacy);
        if legacy_file.exists() {
            let _ = std::fs::remove_file(&legacy_file);
        }
    }

    Ok(())
}

/// Polls `127.0.0.1:<port>` (up to 30 retries x 50ms) until `xray.exe` is listening,
/// aborting immediately with captured stderr if the sidecar exits prematurely.
pub async fn wait_for_sidecar_ready(
    sidecar: &mut CoreProcessManager,
    port: u16,
) -> Result<(), WindowsError> {
    let addr: std::net::SocketAddr = ([127, 0, 0, 1], port).into();

    for _ in 0..30 {
        if let Ok(Some(status)) = sidecar.try_wait() {
            tokio::time::sleep(std::time::Duration::from_millis(30)).await;
            let stderr = sidecar.recent_stderr();
            let msg = if stderr.is_empty() {
                format!("xray.exe exited prematurely with status {}", status)
            } else {
                format!("xray.exe exited prematurely ({}): {}", status, stderr)
            };
            return Err(WindowsError::ProcessStart(msg));
        }

        let listening = tokio::task::spawn_blocking(move || {
            std::net::TcpStream::connect_timeout(
                &addr,
                std::time::Duration::from_millis(50),
            )
            .is_ok()
        })
        .await
        .unwrap_or(false);

        if listening {
            return Ok(());
        }

        tokio::time::sleep(std::time::Duration::from_millis(50)).await;
    }

    let stderr = sidecar.recent_stderr();
    sidecar.terminate().await?;
    let msg = if stderr.is_empty() {
        format!("xray.exe did not start listening on 127.0.0.1:{} within timeout", port)
    } else {
        format!(
            "xray.exe did not start listening on 127.0.0.1:{} within timeout: {}",
            port, stderr
        )
    };
    Err(WindowsError::ProcessStart(msg))
}

/// Manages the lifecycle of a child core process (`sing-box.exe` or `xray.exe`).
///
/// Guaranteed safety invariants:
/// 1. The process is spawned with `CREATE_NO_WINDOW` (never flashes a console window).
/// 2. Bound immediately to a `SafeJobObject` with `KILL_ON_JOB_CLOSE`.
/// 3. Bound to Tokio's `kill_on_drop(true)`.
/// 4. Stdout and Stderr are asynchronously pumped line-by-line without blocking OS pipes.
#[derive(Debug)]
pub struct CoreProcessManager {
    child: Child,
    job: Arc<SafeJobObject>,
    pid: u32,
    recent_stderr: Arc<StdMutex<Vec<String>>>,
}

impl CoreProcessManager {
    /// Spawns a core process without a console window and assigns it to the lifecycle Job Object.
    pub fn spawn_core(
        exe_path: &Path,
        args: Vec<String>,
        job: Arc<SafeJobObject>,
    ) -> Result<Self, WindowsError> {
        let working_dir = exe_path
            .parent()
            .unwrap_or_else(|| Path::new("."));
        Self::spawn_core_with_workdir(exe_path, args, job, working_dir)
    }

    /// Spawns a core process with an explicit working directory and assigns it to the lifecycle Job Object.
    pub fn spawn_core_with_workdir(
        exe_path: &Path,
        args: Vec<String>,
        job: Arc<SafeJobObject>,
        working_dir: &Path,
    ) -> Result<Self, WindowsError> {
        if !exe_path.exists() {
            return Err(WindowsError::ProcessStart(format!(
                "Core executable not found at: {}",
                exe_path.display()
            )));
        }

        let mut cmd = Command::new(exe_path);
        cmd.args(args)
            .current_dir(working_dir)
            .creation_flags(CREATE_NO_WINDOW.0)
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .kill_on_drop(true)
            .env("NO_COLOR", "1")
            .env("FORCE_COLOR", "0")
            .env("XRAY_LOCATION_ASSET", working_dir);

        let child = cmd.spawn().map_err(|e| {
            WindowsError::ProcessStart(format!(
                "Failed to spawn core '{}': {}",
                exe_path.display(),
                e
            ))
        })?;

        let pid = child.id().unwrap_or(0);

        // Assign the newly spawned process to the Job Object
        let raw_handle = child
            .raw_handle()
            .ok_or(WindowsError::MissingProcessHandle)?;
        let win_handle = HANDLE(raw_handle as _);

        job.assign_process(win_handle)?;

        tracing::info!(
            "Successfully started core '{}' (PID {}) in working dir '{}' and assigned to Job Object",
            exe_path.display(),
            pid,
            working_dir.display()
        );

        Ok(Self {
            child,
            job,
            pid,
            recent_stderr: Arc::new(StdMutex::new(Vec::new())),
        })
    }

    /// Starts non-blocking asynchronous streaming of stdout and stderr into the provided channel.
    pub fn start_log_streaming(&mut self, sender: Sender<LogLine>) {
        if let Some(stdout) = self.child.stdout.take() {
            tokio::spawn(pump(stdout, LogStream::Stdout, sender.clone(), None));
        }
        if let Some(stderr) = self.child.stderr.take() {
            tokio::spawn(pump(stderr, LogStream::Stderr, sender, Some(self.recent_stderr.clone())));
        }
    }

    /// Polls whether the child process has exited without blocking.
    pub fn try_wait(&mut self) -> std::io::Result<Option<ExitStatus>> {
        self.child.try_wait()
    }

    /// Returns captured recent stderr lines joined by newline.
    pub fn recent_stderr(&self) -> String {
        self.recent_stderr
            .lock()
            .map(|buf| buf.join("\n"))
            .unwrap_or_default()
    }

    pub async fn terminate(&mut self) -> Result<(), WindowsError> {
        let mut errors = Vec::new();
        let exited = match self.child.try_wait() {
            Ok(status) => status.is_some(),
            Err(e) => {
                errors.push(format!("try_wait: {e}"));
                false
            }
        };
        if !exited {
            if let Err(e) = self.child.start_kill() {
                errors.push(format!("start_kill: {e}"));
            }
            if let Err(e) = self.job.terminate(1) {
                errors.push(format!("TerminateJobObject: {e}"));
            }
        }
        match tokio::time::timeout(std::time::Duration::from_secs(4), self.child.wait()).await {
            Ok(Ok(_)) => {}
            Ok(Err(e)) => errors.push(format!("wait: {e}")),
            Err(_) => errors.push("exit timeout (4s)".into()),
        }
        if !errors.is_empty() {
            return Err(
                std::io::Error::other(format!("PID {}: {}", self.pid, errors.join("; "))).into(),
            );
        }
        Ok(())
    }

    pub fn pid(&self) -> u32 {
        self.pid
    }

    /// Returns a reference to the associated Job Object.
    pub fn job(&self) -> &Arc<SafeJobObject> {
        &self.job
    }
}

/// Checks if a process with the given PID is currently active.
pub fn is_pid_running(pid: u32) -> bool {
    if pid == 0 {
        return false;
    }
    use windows::Win32::System::Threading::{
        GetExitCodeProcess, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION,
    };
    use windows::Win32::Foundation::CloseHandle;

    // SAFETY: OpenProcess only takes a numeric PID and returns a process handle that
    // we validate and immediately close after querying its exit code.
    unsafe {
        let handle = match OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid) {
            Ok(h) => h,
            Err(_) => return false,
        };

        let mut exit_code = 0u32;
        let res = GetExitCodeProcess(handle, &mut exit_code);
        let _ = CloseHandle(handle);

        res.is_ok() && exit_code == 259 // STILL_ACTIVE = 259
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    #[tokio::test]
    async fn malformed_output_does_not_close_pipe_or_hide_final_panic() {
        let mut bytes = vec![b'x'; MAX_CORE_LINE * 2];
        bytes.extend_from_slice(b"\n\xff\npanic: final frame");
        let (tx, mut rx) = tokio::sync::mpsc::channel(4);
        pump(bytes.as_slice(), LogStream::Stderr, tx, None).await;
        assert!(rx.recv().await.unwrap().text.contains("oversized"));
        assert_eq!(rx.recv().await.unwrap().text, "\u{fffd}");
        assert_eq!(rx.recv().await.unwrap().text, "panic: final frame");
        assert!(rx.recv().await.is_none());
    }

    #[test]
    fn test_spawn_nonexistent_exe_fails_gracefully() {
        let job = Arc::new(SafeJobObject::new().expect("Create Job Object"));
        let bad_path = PathBuf::from("C:\\nonexistent_buster_core.exe");

        let res = CoreProcessManager::spawn_core(&bad_path, vec![], job);
        assert!(res.is_err());
        match res.unwrap_err() {
            WindowsError::ProcessStart(msg) => {
                assert!(msg.contains("Core executable not found"));
            }
            other => panic!("Unexpected error: {:?}", other),
        }
    }

    #[test]
    fn optional_adblock_sync_handles_absence_and_same_size_updates() {
        let base = std::env::temp_dir().join(format!("buster-ads-{}", std::process::id()));
        let src = base.join("cores");
        let dst = base.join("runtime");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::create_dir_all(&dst).unwrap();
        let dirs = std::slice::from_ref(&src);
        sync_from_directories(&dst,dirs).unwrap();
        assert!(!dst.join(ADBLOCK_SRS).exists());
        for payload in [b"old",b"new"] {
            std::fs::write(src.join(ADBLOCK_SRS),payload).unwrap();
            sync_from_directories(&dst,dirs).unwrap();
            assert_eq!(std::fs::read(dst.join(ADBLOCK_SRS)).unwrap(),payload);
        }
        std::fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn same_length_asset_changes_are_synced_and_failures_are_reported() {
        let base = std::env::temp_dir().join(format!("sync-hash-{}", std::process::id()));
        let src = base.join("cores");
        let dst = base.join("runtime");
        std::fs::create_dir_all(&src).unwrap();
        std::fs::create_dir_all(&dst).unwrap();
        let name = "geosite-ru.srs";
        std::fs::write(src.join(name), b"new").unwrap();
        std::fs::write(dst.join(name), b"old").unwrap();
        sync_from_directories(&dst, std::slice::from_ref(&src)).unwrap();
        assert_eq!(std::fs::read(dst.join(name)).unwrap(), b"new");
        std::fs::remove_file(dst.join(name)).unwrap();
        std::fs::create_dir(dst.join(name)).unwrap();
        let err = sync_from_directories(&dst, &[src]).unwrap_err();
        assert!(err.to_string().contains(name));
        std::fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn test_sync_runtime_assets_copies_all_five_and_purges_only_legacy() {
        let base = std::env::temp_dir().join(format!("buster_sync_test_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let src_dir = base.join("src_cores");
        let runtime_dir = base.join("runtime");
        std::fs::create_dir_all(&src_dir).expect("create src_dir");
        std::fs::create_dir_all(&runtime_dir).expect("create runtime_dir");

        for &asset in CORE_COMPONENTS {
            std::fs::write(src_dir.join(asset), format!("payload:{}", asset)).expect("write asset");
        }
        for legacy in LEGACY_RUNTIME_FILES {
            std::fs::write(runtime_dir.join(legacy), b"legacy").expect("write legacy");
        }

        sync_runtime_assets(&runtime_dir, std::slice::from_ref(&src_dir)).expect("sync assets");

        for &asset in CORE_COMPONENTS {
            let synced = runtime_dir.join(asset);
            assert!(synced.is_file(), "expected '{}' to be synced", asset);
        }
        assert!(runtime_dir.join("xray.exe").is_file(), "xray.exe must never be deleted");
        for legacy in LEGACY_RUNTIME_FILES {
            assert!(!runtime_dir.join(legacy).exists(), "legacy '{}' should be purged", legacy);
        }

        let _ = std::fs::remove_dir_all(&base);
    }
}
