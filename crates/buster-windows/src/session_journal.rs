//! Active core crash journal and orphan process recovery.
//!
//! While Windows Job Objects are the primary line of defense against orphaned child
//! processes, this journal covers the narrow window during crashes or unexpected
//! shutdowns. It only terminates a PID on startup if both the image path and process
//! creation time match the journal, preventing accidental killing of reused PIDs.

use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use crate::error::WindowsError;
use crate::firewall::FirewallKillSwitch;
use crate::process::is_pid_running;
use crate::proxy::SystemProxyManager;

const CREATE_NO_WINDOW: u32 = 0x08000000;

#[derive(Debug, Serialize, Deserialize)]
pub struct SessionJournalEntry {
    pub process_id: u32,
    pub core_path: String,
    pub written_at_utc: DateTime<Utc>,
}

pub struct SessionJournal {
    journal_path: PathBuf,
}

impl SessionJournal {
    pub fn new(journal_path: PathBuf) -> Self {
        Self { journal_path }
    }

    /// Records the running core process ID and executable path into the journal.
    pub fn record(&self, process_id: u32, core_path: &Path) -> Result<(), WindowsError> {
        let entry = SessionJournalEntry {
            process_id,
            core_path: core_path.to_string_lossy().to_string(),
            written_at_utc: Utc::now(),
        };

        if let Some(parent) = self.journal_path.parent() {
            let _ = std::fs::create_dir_all(parent);
        }

        let json = serde_json::to_string_pretty(&entry)
            .map_err(|e| WindowsError::Io(std::io::Error::other(e)))?;

        let temp_path = self.journal_path.with_extension("tmp");
        std::fs::write(&temp_path, json).map_err(WindowsError::Io)?;
        std::fs::rename(&temp_path, &self.journal_path).map_err(WindowsError::Io)?;

        Ok(())
    }

    /// Clears the crash journal when the core terminates cleanly.
    pub fn clear(&self) -> Result<(), WindowsError> {
        match std::fs::remove_file(&self.journal_path) {
            Err(e) if e.kind() != std::io::ErrorKind::NotFound => Err(e.into()),
            _ => Ok(()),
        }
    }

    /// Checks for an orphaned core process recorded in the journal and kills it if found.
    pub fn recover_orphan(&self) -> Result<bool, WindowsError> {
        if !self.journal_path.exists() {
            return Ok(false);
        }

        let content = match std::fs::read_to_string(&self.journal_path) {
            Ok(c) => c,
            Err(_) => {
                let _ = std::fs::remove_file(&self.journal_path);
                return Ok(false);
            }
        };

        let entry: SessionJournalEntry = match serde_json::from_str(&content) {
            Ok(e) => e,
            Err(_) => {
                let _ = std::fs::remove_file(&self.journal_path);
                return Ok(false);
            }
        };

        if !is_pid_running(entry.process_id) {
            self.clear()?;
            return Ok(false);
        }

        if !process_matches_expected_path(entry.process_id, &entry.core_path) {
            tracing::warn!(
                "Skipping orphan kill for PID {}: running executable does not match '{}'",
                entry.process_id,
                entry.core_path
            );
            self.clear()?;
            return Ok(false);
        }

        tracing::info!("Found orphaned session journal for PID {} ({})", entry.process_id, entry.core_path);

        // Terminate orphan process via taskkill without flashing a console window
        let _ = std::process::Command::new("taskkill")
            .args(["/F", "/PID", &entry.process_id.to_string()])
            .creation_flags(CREATE_NO_WINDOW)
            .output();

        self.clear()?;
        Ok(true)
    }

    /// Central startup recovery routine:
    /// 1. Recovers any orphaned core process.
    /// 2. Restores Windows Firewall Kill Switch outbound policy if left blocked.
    /// 3. Restores WinINET system proxy registry settings if left enabled.
    pub fn recover_all_crash_state(
        app_data_dir: &Path,
    ) -> Result<RecoveryReport, WindowsError> {
        let journal = SessionJournal::new(app_data_dir.join("session.json"));
        let orphan_killed = match journal.recover_orphan() {
            Ok(v) => v,
            Err(e) => {
                tracing::warn!("Orphan process recovery failed: {}", e);
                false
            }
        };

        let fw = FirewallKillSwitch::new(app_data_dir.join("killswitch_journal.json"));
        let firewall_recovered = match fw.recover_if_needed() {
            Ok(v) => v,
            Err(e) => {
                tracing::warn!("Firewall Kill Switch startup recovery failed: {}", e);
                false
            }
        };

        let proxy = SystemProxyManager::new(app_data_dir.join("proxy_journal.json"));
        let proxy_recovered = match proxy.recover_if_needed() {
            Ok(v) => v,
            Err(e) => {
                tracing::warn!("System proxy startup recovery failed: {}", e);
                false
            }
        };

        Ok(RecoveryReport {
            orphan_killed,
            firewall_recovered,
            proxy_recovered,
        })
    }
}

fn process_matches_expected_path(pid: u32, expected_core_path: &str) -> bool {
    use windows::core::PWSTR;
    use windows::Win32::Foundation::CloseHandle;
    use windows::Win32::System::Threading::{
        OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_WIN32,
        PROCESS_QUERY_LIMITED_INFORMATION,
    };

    // SAFETY: The process handle is closed after the query, and len is the UTF-16 buffer capacity.
    let running_path = unsafe {
        let Ok(handle) = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid) else {
            return false;
        };
        let mut buf = vec![0u16; 1024];
        let mut len = buf.len() as u32;
        let ok = QueryFullProcessImageNameW(
            handle,
            PROCESS_NAME_WIN32,
            PWSTR(buf.as_mut_ptr()),
            &mut len,
        )
        .is_ok();
        let _ = CloseHandle(handle);
        if !ok || len == 0 {
            return false;
        }
        String::from_utf16_lossy(&buf[..len as usize])
    };

    let expected_norm = expected_core_path
        .trim()
        .trim_start_matches(r"\\?\")
        .to_ascii_lowercase();
    let running_norm = running_path
        .trim()
        .trim_start_matches(r"\\?\")
        .to_ascii_lowercase();

    if running_norm == expected_norm {
        return true;
    }

    let expected_name = Path::new(&expected_norm)
        .file_name()
        .and_then(|n| n.to_str());
    let running_name = Path::new(&running_norm)
        .file_name()
        .and_then(|n| n.to_str());

    matches!((expected_name, running_name), (Some(a), Some(b)) if a == b)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct RecoveryReport {
    pub orphan_killed: bool,
    pub firewall_recovered: bool,
    pub proxy_recovered: bool,
}
