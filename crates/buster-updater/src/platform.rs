use super::{Job, System};
use anyhow::{bail, ensure, Context, Result};
use std::{
    ffi::OsString,
    mem::size_of,
    os::windows::{ffi::OsStringExt, process::CommandExt},
    path::{Path, PathBuf},
    thread,
    time::{Duration, Instant},
};
use windows::{
    core::{w, Interface, BSTR, HSTRING, PCWSTR, PWSTR, VARIANT},
    Win32::{
        Foundation::*,
        Storage::FileSystem::{MoveFileExW, MOVEFILE_DELAY_UNTIL_REBOOT},
        System::{Com::*, Diagnostics::ToolHelp::*, Services::*, Threading::*},
        UI::Shell::*,
    },
};

struct Handle(HANDLE);
impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: sole owner of a valid process or snapshot handle.
        unsafe {
            let _ = CloseHandle(self.0);
        }
    }
}
struct Service(SC_HANDLE);
impl Drop for Service {
    fn drop(&mut self) {
        // SAFETY: sole owner of a successful SCM open.
        unsafe {
            let _ = CloseServiceHandle(self.0);
        }
    }
}

fn image(handle: &Handle) -> Result<PathBuf> {
    let mut buffer = vec![0u16; 32768];
    let mut len = buffer.len() as u32;
    // SAFETY: process handle is live and buffer holds len UTF-16 code units.
    unsafe {
        QueryFullProcessImageNameW(
            handle.0,
            PROCESS_NAME_FORMAT(0),
            PWSTR(buffer.as_mut_ptr()),
            &mut len,
        )?;
    }
    Ok(PathBuf::from(OsString::from_wide(&buffer[..len as usize])))
}

fn exited(handle: &Handle, ms: u32) -> Result<bool> {
    // SAFETY: handle has SYNCHRONIZE access and lives across the wait.
    match unsafe { WaitForSingleObject(handle.0, ms) } {
        WAIT_OBJECT_0 => Ok(true),
        WAIT_TIMEOUT => Ok(false),
        _ => Err(std::io::Error::last_os_error().into()),
    }
}

pub fn wait_parent(pid: u32, install: &Path) -> Result<()> {
    ensure!(pid != std::process::id(), "Invalid parent PID");
    let rights = PROCESS_SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION;
    // SAFETY: OpenProcess checks the PID and access mask. The guard owns the result.
    let parent = match unsafe { OpenProcess(rights, false, pid) } {
        Ok(h) => Handle(h),
        Err(e) if e.code() == ERROR_INVALID_PARAMETER.to_hresult() => return Ok(()),
        Err(e) => return Err(e.into()),
    };
    if exited(&parent, 30_000)? {
        return Ok(());
    }
    let actual = image(&parent)?.canonicalize()?;
    ensure!(
        ["BusterVPN.exe", "buster-app.exe"]
            .iter()
            .any(|name| install.join(name).canonicalize().is_ok_and(|p| p == actual)),
        "Parent image mismatch"
    );
    if exited(&parent, 0)? {
        return Ok(());
    }
    // SAFETY: the original handle pins the PID. Only the validated installed client is eligible.
    unsafe {
        let target = Handle(OpenProcess(rights | PROCESS_TERMINATE, false, pid)?);
        if !exited(&parent, 0)? {
            TerminateProcess(target.0, 1)?;
        }
    }
    ensure!(
        exited(&parent, 5000)?,
        "Parent still running after termination"
    );
    Ok(())
}

fn scm_error(e: windows::core::Error) -> anyhow::Error {
    anyhow::anyhow!("SCM Win32 {}: {e}", e.code().0 as u32 & 0xffff)
}

impl Service {
    fn status(&self) -> Result<SERVICE_STATUS_PROCESS> {
        let mut status = SERVICE_STATUS_PROCESS::default();
        // SAFETY: exclusive writable bytes of a fixed-size Win32 POD with integer fields.
        unsafe {
            let bytes = std::slice::from_raw_parts_mut(
                (&mut status as *mut SERVICE_STATUS_PROCESS).cast(),
                size_of::<SERVICE_STATUS_PROCESS>(),
            );
            QueryServiceStatusEx(self.0, SC_STATUS_PROCESS_INFO, Some(bytes), &mut 0)
                .map_err(scm_error)?;
        }
        Ok(status)
    }

    fn transition(&self, start: bool) -> Result<()> {
        let goal = if start {
            SERVICE_RUNNING
        } else {
            SERVICE_STOPPED
        };
        let deadline = Instant::now() + Duration::from_secs(if start { 15 } else { 20 });
        let mut sent = false;
        loop {
            let status = self.status()?;
            let state = status.dwCurrentState;
            if state == goal {
                return Ok(());
            }
            if Instant::now() >= deadline {
                bail!(
                    "Win32 1460: service state {}, exit {}",
                    state.0,
                    status.dwWin32ExitCode
                );
            }
            // SAFETY: handle stays open, status is writable, no start arguments are passed.
            unsafe {
                if start && state == SERVICE_STOPPED {
                    ensure!(
                        !sent,
                        "Service exited: Win32 {}, service {}",
                        status.dwWin32ExitCode,
                        status.dwServiceSpecificExitCode
                    );
                    StartServiceW(self.0, None).map_err(scm_error)?;
                    sent = true;
                } else if !start
                    && !sent
                    && state != SERVICE_STOP_PENDING
                    && state != SERVICE_START_PENDING
                {
                    match ControlService(
                        self.0,
                        SERVICE_CONTROL_STOP,
                        &mut SERVICE_STATUS::default(),
                    ) {
                        Ok(()) => sent = true,
                        Err(e) if e.code() == ERROR_SERVICE_NOT_ACTIVE.to_hresult() => {
                            return Ok(())
                        }
                        Err(e) => return Err(scm_error(e)),
                    }
                }
            }
            thread::sleep(Duration::from_millis(150));
        }
    }
}

#[derive(Default)]
pub struct Windows(Option<Service>);

impl System for Windows {
    fn wait(&mut self, job: &Job) -> Result<()> {
        wait_parent(job.parent_pid, &job.install_dir)
    }
    fn running(&mut self) -> Result<Option<bool>> {
        // SAFETY: local manager, default database, static service name, owned results.
        let svc = unsafe {
            let manager = Service(
                OpenSCManagerW(PCWSTR::null(), PCWSTR::null(), SC_MANAGER_CONNECT)
                    .map_err(scm_error)?,
            );
            match OpenServiceW(
                manager.0,
                w!("BusterVPNService"),
                SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP,
            ) {
                Ok(s) => Service(s),
                Err(e) if e.code() == ERROR_SERVICE_DOES_NOT_EXIST.to_hresult() => return Ok(None),
                Err(e) => return Err(scm_error(e)),
            }
        };
        let state = svc.status()?.dwCurrentState;
        if state == SERVICE_STOP_PENDING {
            svc.transition(false)?;
        }
        self.0 = Some(svc);
        Ok(Some(
            state != SERVICE_STOPPED && state != SERVICE_STOP_PENDING,
        ))
    }
    fn stop(&mut self) -> Result<()> {
        self.0
            .as_ref()
            .context("Missing service")?
            .transition(false)
    }
    fn start(&mut self) -> Result<()> {
        self.0.as_ref().context("Missing service")?.transition(true)
    }
    fn launch(&mut self, exe: &Path) -> Result<()> {
        let dir = exe.parent().context("Missing launch directory")?;
        // SAFETY: IsUserAnAdmin takes no arguments and checks the calling context.
        if unsafe { IsUserAnAdmin() }.as_bool() {
            let existing = clients(exe)?;
            shell_launch(exe, dir)?;
            let deadline = Instant::now() + Duration::from_secs(8);
            loop {
                for (id, handle) in clients(exe)? {
                    if !existing.iter().any(|(old, _)| *old == id) {
                        ensure!(!exited(&handle, 1500)?, "Client exited immediately");
                        return Ok(());
                    }
                }
                ensure!(Instant::now() < deadline, "Explorer launch timed out");
                thread::sleep(Duration::from_millis(100));
            }
        }
        let mut child = std::process::Command::new(exe)
            .current_dir(dir)
            .creation_flags(0x0800_0000)
            .spawn()?;
        thread::sleep(Duration::from_millis(1500));
        ensure!(child.try_wait()?.is_none(), "Client exited immediately");
        Ok(())
    }
}

fn clients(exe: &Path) -> Result<Vec<(u32, Handle)>> {
    let expected = exe.canonicalize()?;
    let mut found = Vec::new();
    let mut entry = PROCESSENTRY32W {
        dwSize: size_of::<PROCESSENTRY32W>() as u32,
        ..Default::default()
    };
    // SAFETY: initialized entry size, snapshot owned for the iteration, process handles scoped.
    unsafe {
        let snapshot = Handle(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)?);
        Process32FirstW(snapshot.0, &mut entry)?;
        loop {
            let n = entry
                .szExeFile
                .iter()
                .position(|v| *v == 0)
                .unwrap_or(entry.szExeFile.len());
            if String::from_utf16_lossy(&entry.szExeFile[..n]).eq_ignore_ascii_case("BusterVPN.exe")
            {
                if let Ok(h) = OpenProcess(
                    PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SYNCHRONIZE,
                    false,
                    entry.th32ProcessID,
                ) {
                    let handle = Handle(h);
                    if image(&handle).is_ok_and(|p| p.canonicalize().is_ok_and(|v| v == expected)) {
                        found.push((entry.th32ProcessID, handle));
                    }
                }
            }
            if Process32NextW(snapshot.0, &mut entry).is_err() {
                break;
            }
        }
    }
    Ok(found)
}

struct Apartment;
impl Drop for Apartment {
    fn drop(&mut self) {
        // SAFETY: paired with successful STA initialization on this same thread.
        unsafe {
            CoUninitialize();
        }
    }
}

fn shell_launch(exe: &Path, dir: &Path) -> Result<()> {
    // SAFETY: all interfaces and owned automation arguments stay on the initialized
    // STA and are released before CoUninitialize. Dispatch belongs to desktop Explorer.
    unsafe {
        CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok()?;
        let _apartment = Apartment;
        let shell: IShellWindows = CoCreateInstance(&ShellWindows, None, CLSCTX_LOCAL_SERVER)?;
        let desktop = shell.FindWindowSW(
            &VARIANT::from(CSIDL_DESKTOP as i32),
            &VARIANT::default(),
            SWC_DESKTOP,
            &mut 0,
            SWFO_NEEDDISPATCH,
        )?;
        let browser: IShellBrowser = desktop
            .cast::<IServiceProvider>()?
            .QueryService(&SID_STopLevelBrowser)?;
        let folder: IShellFolderViewDual = browser
            .QueryActiveShellView()?
            .GetItemObject::<IDispatch>(SVGIO_BACKGROUND)?
            .cast()?;
        let dispatch: IShellDispatch2 = folder.Application()?.cast()?;
        let path = BSTR::from(exe.to_str().context("Invalid executable path")?);
        let cwd = VARIANT::from(BSTR::from(
            dir.to_str().context("Invalid working directory")?,
        ));
        dispatch.ShellExecute(
            &path,
            &VARIANT::default(),
            &cwd,
            &VARIANT::default(),
            &VARIANT::from(1i32),
        )?;
    }
    Ok(())
}

pub fn schedule_delete(path: &Path) -> Result<()> {
    let name = HSTRING::from(path.as_os_str());
    // SAFETY: valid UTF-16 filename, null destination requests deletion after reboot.
    unsafe {
        MoveFileExW(&name, PCWSTR::null(), MOVEFILE_DELAY_UNTIL_REBOOT)?;
    }
    Ok(())
}
