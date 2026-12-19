use std::path::Path;
use std::time::Duration;
use anyhow::{bail, Context, Result};
use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use serde_json::Value;
use tokio::io::{AsyncBufRead, AsyncBufReadExt, AsyncReadExt, AsyncWriteExt, BufReader};
use tokio::net::windows::named_pipe::{ClientOptions, NamedPipeServer, ServerOptions};

use buster_core::models::ConnectionStatus;
use crate::log::LogLine;

pub const SERVICE_NAME: &str = "BusterVPNService";
pub const SERVICE_DISPLAY_NAME: &str = "BusterVPN Background Service";
pub const PIPE_NAME: &str = r"\\.\pipe\BusterVPNService";
pub const PIPE_SDDL: &str = "D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)(A;;GRGW;;;AU)";
pub const MAX_IPC_RECORD_BYTES: usize = 2 * 1024 * 1024;
pub const MAX_PIPE_ACCESS_DENIED_RETRIES: u32 = 3;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PipeCreateErrorAction {
    Retry { delay: Duration },
    FatalAccessDenied { another_instance_running: bool },
}

/// Classifies a named pipe creation failure so `ERROR_ACCESS_DENIED` retries are strictly bounded.
pub fn classify_pipe_create_error(
    err: &std::io::Error,
    consecutive_access_denied: u32,
    max_access_denied_retries: u32,
    another_instance_running: bool,
) -> PipeCreateErrorAction {
    const WIN32_ERROR_ACCESS_DENIED: i32 = 5;
    let is_access_denied = err.raw_os_error() == Some(WIN32_ERROR_ACCESS_DENIED)
        || err.kind() == std::io::ErrorKind::PermissionDenied;

    if is_access_denied {
        if consecutive_access_denied >= max_access_denied_retries {
            return PipeCreateErrorAction::FatalAccessDenied {
                another_instance_running,
            };
        }
        return PipeCreateErrorAction::Retry {
            delay: Duration::from_millis(250),
        };
    }

    PipeCreateErrorAction::Retry {
        delay: Duration::from_millis(500),
    }
}

/// Checks whether an existing `\\.\pipe\BusterVPNService` server instance already exists.
/// Returns `true` if connecting succeeds, reports `ERROR_PIPE_BUSY` (231), or reports `ERROR_ACCESS_DENIED` (5),
/// because all three prove the named pipe object is currently owned by a running instance.
pub async fn is_pipe_server_reachable() -> bool {
    const WIN32_ERROR_ACCESS_DENIED: i32 = 5;
    const WIN32_ERROR_PIPE_BUSY: i32 = 231;
    match ClientOptions::new().open(PIPE_NAME) {
        Ok(_client) => true,
        Err(e) => matches!(
            e.raw_os_error(),
            Some(WIN32_ERROR_PIPE_BUSY) | Some(WIN32_ERROR_ACCESS_DENIED)
        ),
    }
}

struct SecurityDescriptorGuard(*mut std::ffi::c_void);

impl Drop for SecurityDescriptorGuard {
    fn drop(&mut self) {
        if !self.0.is_null() {
            // SAFETY: `self.0` was allocated by `ConvertStringSecurityDescriptorToSecurityDescriptorW` and has not been freed yet.
            unsafe {
                let _ = windows::Win32::Foundation::LocalFree(
                    windows::Win32::Foundation::HLOCAL(self.0),
                );
            }
        }
    }
}

/// Creates a Named Pipe server with an explicit DACL allowing Interactive/Authenticated Users local read/write access.
pub fn create_ipc_pipe_server(pipe_name: &str, first_pipe_instance: bool) -> std::io::Result<NamedPipeServer> {
    use windows::Win32::Security::Authorization::{
        ConvertStringSecurityDescriptorToSecurityDescriptorW, SDDL_REVISION_1,
    };
    use windows::Win32::Security::{PSECURITY_DESCRIPTOR, SECURITY_ATTRIBUTES};

    let sddl_w: Vec<u16> = PIPE_SDDL.encode_utf16().chain(std::iter::once(0)).collect();
    let mut sd = PSECURITY_DESCRIPTOR::default();

    // SAFETY: `sddl_w` is a valid null-terminated UTF-16 string and `sd` is freed by `SecurityDescriptorGuard` when dropped.
    unsafe {
        ConvertStringSecurityDescriptorToSecurityDescriptorW(
            windows::core::PCWSTR(sddl_w.as_ptr()),
            SDDL_REVISION_1,
            &mut sd,
            None,
        )
        .map_err(|e| std::io::Error::other(format!("SDDL parse failed: {}", e)))?;
    }
    let _sd_guard = SecurityDescriptorGuard(sd.0);

    let mut sa = SECURITY_ATTRIBUTES {
        nLength: std::mem::size_of::<SECURITY_ATTRIBUTES>() as u32,
        lpSecurityDescriptor: sd.0,
        bInheritHandle: false.into(),
    };

    let mut opts = ServerOptions::new();
    opts.first_pipe_instance(first_pipe_instance)
        .reject_remote_clients(true);

    // SAFETY: `sa` and its `lpSecurityDescriptor` stay valid for the synchronous `CreateNamedPipeW` call inside `create_with_security_attributes_raw`.
    unsafe { opts.create_with_security_attributes_raw(pipe_name, &mut sa as *mut SECURITY_ATTRIBUTES as *mut std::ffi::c_void) }
}

#[derive(Debug, thiserror::Error)]
pub enum BoundedReadError {
    #[error("IPC record exceeded maximum size of {limit} bytes")]
    Oversized { limit: usize },
    #[error("IPC record contained invalid UTF-8: {0}")]
    InvalidUtf8(#[from] std::string::FromUtf8Error),
    #[error("IPC read failed: {0}")]
    Io(#[from] std::io::Error),
}

/// Reads a single newline-delimited record without accumulating more than `max_payload_bytes + 1` bytes.
pub async fn read_bounded_line<R: AsyncBufRead + Unpin>(
    reader: &mut R,
    max_payload_bytes: usize,
) -> std::result::Result<Option<String>, BoundedReadError> {
    let mut buf = Vec::new();
    let take_limit = (max_payload_bytes as u64).saturating_add(1);
    let mut limited = reader.take(take_limit);
    let n = limited.read_until(b'\n', &mut buf).await?;

    if n == 0 {
        return Ok(None);
    }

    if buf.ends_with(b"\n") {
        buf.pop();
        if buf.ends_with(b"\r") {
            buf.pop();
        }
        if buf.len() > max_payload_bytes {
            return Err(BoundedReadError::Oversized {
                limit: max_payload_bytes,
            });
        }
        return Ok(Some(String::from_utf8(buf)?));
    }

    if buf.len() > max_payload_bytes {
        return Err(BoundedReadError::Oversized {
            limit: max_payload_bytes,
        });
    }

    Ok(Some(String::from_utf8(buf)?))
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct IpcRequest {
    pub id: u64,
    pub method: String,
    pub params: Option<Value>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct IpcResponse {
    pub id: u64,
    pub result: Option<Value>,
    pub error: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ConnectTunnelParams {
    pub profile_name: String,
    pub core_kind: String, // "xray", "hysteria2", "sing-box"
    pub config_content: String,
    pub config_filename: String,
    pub core_args: Vec<String>,
    pub server_host: String,
    pub server_ips: Vec<String>,
    pub dns_servers: Vec<String>,
    pub kill_switch: bool,
    pub tun_enabled: bool,
    pub cores_dir: Option<String>,
    #[serde(default)]
    pub sidecar_config: Option<String>,
    #[serde(default)]
    pub sidecar_filename: Option<String>,
    #[serde(default)]
    pub sidecar_args: Option<Vec<String>>,
    #[serde(default)]
    pub http_port: Option<u16>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ServiceStatusReport {
    pub status: ConnectionStatus,
    pub active_profile: Option<String>,
    pub connected_at: Option<DateTime<Utc>>,
    pub core_pid: Option<u32>,
    pub tun_enabled: bool,
    pub kill_switch: bool,
    pub auto_connect_on_boot: bool,
    #[serde(default)]
    pub http_port: Option<u16>,
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
pub struct ServiceConfig {
    pub auto_connect_on_boot: bool,
    pub last_connect_params: Option<ConnectTunnelParams>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum WindowsServiceState {
    Running,
    Stopped,
    NotInstalled,
    StartPending,
    StopPending,
    Other(u32),
}

/// Helper client communicating with BusterVPNService over Named Pipe.
pub struct BusterServiceClient;

impl BusterServiceClient {
    /// Tests if the named pipe can be opened.
    pub async fn is_service_available() -> bool {
        ClientOptions::new().open(PIPE_NAME).is_ok()
    }

    /// Sends an IPC request over the named pipe and awaits the response.
    pub async fn send_request(method: &str, params: Option<Value>) -> Result<Value> {
        let mut client_opt = None;
        let mut last_err = None;
        for _ in 0..15 {
            match ClientOptions::new().open(PIPE_NAME) {
                Ok(c) => {
                    client_opt = Some(c);
                    break;
                }
                Err(e) => {
                    last_err = Some(e);
                    tokio::time::sleep(Duration::from_millis(50)).await;
                }
            }
        }
        let client = client_opt.ok_or_else(|| {
            anyhow::anyhow!("Failed to connect to BusterVPNService named pipe: {:?}", last_err)
        })?;

        let (reader, mut writer) = tokio::io::split(client);
        let mut buf_reader = BufReader::new(reader);

        let req = IpcRequest {
            id: 1,
            method: method.to_string(),
            params,
        };

        let mut req_str = serde_json::to_string(&req)?;
        req_str.push('\n');

        tokio::time::timeout(Duration::from_secs(4), writer.write_all(req_str.as_bytes()))
            .await
            .context("Timed out writing to named pipe")??;

        writer.flush().await?;

        let line = tokio::time::timeout(
            Duration::from_secs(12),
            read_bounded_line(&mut buf_reader, MAX_IPC_RECORD_BYTES),
        )
        .await
        .context("Timed out waiting for response from BusterVPNService")?
        .context("Failed to read response from BusterVPNService")?
        .ok_or_else(|| anyhow::anyhow!("Empty response from BusterVPNService"))?;

        if line.trim().is_empty() {
            bail!("Empty response from BusterVPNService");
        }

        let resp: IpcResponse = serde_json::from_str(&line)
            .with_context(|| format!("Failed to parse response: {}", line))?;

        if let Some(err) = resp.error {
            bail!("{}", err);
        }

        Ok(resp.result.unwrap_or(Value::Null))
    }

    pub async fn ping() -> Result<String> {
        let res = Self::send_request("Ping", None).await?;
        Ok(res.as_str().unwrap_or("Pong").to_string())
    }

    pub async fn get_status() -> Result<ServiceStatusReport> {
        let res = Self::send_request("GetStatus", None).await?;
        let report: ServiceStatusReport = serde_json::from_value(res)?;
        Ok(report)
    }

    pub async fn connect_tunnel(params: ConnectTunnelParams) -> Result<()> {
        let val = serde_json::to_value(params)?;
        Self::send_request("ConnectTunnel", Some(val)).await?;
        Ok(())
    }

    pub async fn disconnect_tunnel() -> Result<()> {
        Self::send_request("DisconnectTunnel", None).await?;
        Ok(())
    }

    pub async fn get_logs() -> Result<Vec<LogLine>> {
        let res = Self::send_request("GetLogs", None).await?;
        let logs: Vec<LogLine> = serde_json::from_value(res)?;
        Ok(logs)
    }

    pub async fn set_auto_connect(enabled: bool) -> Result<()> {
        Self::send_request("SetAutoConnectOnBoot", Some(Value::Bool(enabled))).await?;
        Ok(())
    }

    pub async fn get_service_config() -> Result<ServiceConfig> {
        let res = Self::send_request("GetServiceConfig", None).await?;
        let cfg: ServiceConfig = serde_json::from_value(res)?;
        Ok(cfg)
    }
}

/// Service Control Manager (SCM) lifecycle operations.
pub struct WindowsServiceManager;

impl WindowsServiceManager {
    /// Queries the service status in SCM.
    pub fn query_status() -> WindowsServiceState {
        use windows::Win32::System::Services::*;

        // SAFETY: OpenSCManagerW/OpenServiceW/QueryServiceStatus operate on valid null-terminated UTF-16 buffers and all opened handles are closed before return.
        unsafe {
            let scm = match OpenSCManagerW(None, None, SC_MANAGER_CONNECT) {
                Ok(h) if !h.is_invalid() => h,
                _ => return WindowsServiceState::NotInstalled,
            };

            let name_w: Vec<u16> = SERVICE_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let svc = match OpenServiceW(scm, windows::core::PCWSTR(name_w.as_ptr()), SERVICE_QUERY_STATUS) {
                Ok(h) if !h.is_invalid() => h,
                _ => {
                    let _ = CloseServiceHandle(scm);
                    return WindowsServiceState::NotInstalled;
                }
            };

            let mut status = SERVICE_STATUS::default();
            let res = QueryServiceStatus(svc, &mut status);

            let _ = CloseServiceHandle(svc);
            let _ = CloseServiceHandle(scm);

            if res.is_ok() {
                match status.dwCurrentState {
                    SERVICE_RUNNING => WindowsServiceState::Running,
                    SERVICE_STOPPED => WindowsServiceState::Stopped,
                    SERVICE_START_PENDING => WindowsServiceState::StartPending,
                    SERVICE_STOP_PENDING => WindowsServiceState::StopPending,
                    other => WindowsServiceState::Other(other.0),
                }
            } else {
                WindowsServiceState::NotInstalled
            }
        }
    }

    /// Installs the BusterVPNService Windows Service.
    pub fn install_service(exe_path: &Path) -> Result<()> {
        use windows::Win32::System::Services::*;

        let exe_str = exe_path.to_string_lossy().to_string();
        let bin_path = format!("\"{}\"", exe_str);

        // SAFETY: All UTF-16 string pointers stay alive across CreateServiceW and opened SCM/service handles are closed before returning.
        unsafe {
            let scm = OpenSCManagerW(None, None, SC_MANAGER_ALL_ACCESS)
                .context("Failed to open Service Control Manager with administrative rights")?;

            let name_w: Vec<u16> = SERVICE_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let display_w: Vec<u16> = SERVICE_DISPLAY_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let path_w: Vec<u16> = bin_path.encode_utf16().chain(std::iter::once(0)).collect();

            let svc = CreateServiceW(
                scm,
                windows::core::PCWSTR(name_w.as_ptr()),
                windows::core::PCWSTR(display_w.as_ptr()),
                SERVICE_ALL_ACCESS,
                SERVICE_WIN32_OWN_PROCESS,
                SERVICE_AUTO_START,
                SERVICE_ERROR_NORMAL,
                windows::core::PCWSTR(path_w.as_ptr()),
                None,
                None,
                None,
                None,
                None,
            );

            let res = match svc {
                Ok(h) => {
                    let _ = CloseServiceHandle(h);
                    Ok(())
                }
                Err(e) => Err(anyhow::anyhow!("CreateServiceW failed: {}", e)),
            };

            let _ = CloseServiceHandle(scm);
            res
        }
    }

    /// Uninstalls and deletes the BusterVPNService.
    pub fn uninstall_service() -> Result<()> {
        use windows::Win32::System::Services::*;

        let _ = Self::stop_service();

        // SAFETY: OpenSCManagerW/OpenServiceW/DeleteService use valid null-terminated UTF-16 pointers and close all opened handles.
        unsafe {
            let scm = OpenSCManagerW(None, None, SC_MANAGER_ALL_ACCESS)
                .context("Failed to open Service Control Manager")?;

            let name_w: Vec<u16> = SERVICE_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let delete_access = 0x00010000u32; // DELETE standard access right
            let svc = OpenServiceW(scm, windows::core::PCWSTR(name_w.as_ptr()), delete_access)
                .context("Failed to open BusterVPNService for deletion")?;

            let res = match DeleteService(svc) {
                Ok(_) => Ok(()),
                Err(e) => Err(anyhow::anyhow!("DeleteService failed: {}", e)),
            };

            let _ = CloseServiceHandle(svc);
            let _ = CloseServiceHandle(scm);
            res
        }
    }

    /// Starts BusterVPNService.
    pub fn start_service() -> Result<()> {
        use windows::Win32::System::Services::*;

        // SAFETY: OpenSCManagerW/OpenServiceW/StartServiceW use valid null-terminated UTF-16 pointers and close all opened handles.
        unsafe {
            let scm = OpenSCManagerW(None, None, SC_MANAGER_CONNECT)
                .context("Failed to open Service Control Manager")?;

            let name_w: Vec<u16> = SERVICE_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let svc = OpenServiceW(scm, windows::core::PCWSTR(name_w.as_ptr()), SERVICE_START)
                .context("Failed to open BusterVPNService to start")?;

            let res = match StartServiceW(svc, None) {
                Ok(_) => Ok(()),
                Err(e) => Err(anyhow::anyhow!("StartServiceW failed: {}", e)),
            };

            let _ = CloseServiceHandle(svc);
            let _ = CloseServiceHandle(scm);
            res
        }
    }

    /// Stops BusterVPNService.
    pub fn stop_service() -> Result<()> {
        use windows::Win32::System::Services::*;

        // SAFETY: OpenSCManagerW/OpenServiceW/ControlService use valid null-terminated UTF-16 pointers and close all opened handles.
        unsafe {
            let scm = OpenSCManagerW(None, None, SC_MANAGER_CONNECT)
                .context("Failed to open Service Control Manager")?;

            let name_w: Vec<u16> = SERVICE_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let svc = match OpenServiceW(scm, windows::core::PCWSTR(name_w.as_ptr()), SERVICE_STOP) {
                Ok(h) => h,
                Err(_) => {
                    let _ = CloseServiceHandle(scm);
                    return Ok(());
                }
            };

            let mut status = SERVICE_STATUS::default();
            let _ = ControlService(svc, SERVICE_CONTROL_STOP, &mut status);

            let _ = CloseServiceHandle(svc);
            let _ = CloseServiceHandle(scm);
            Ok(())
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    #[tokio::test]
    async fn test_read_bounded_line_limits_and_framing() {
        let mut exact = BufReader::new(Cursor::new(b"12345678\nrest".to_vec()));
        assert_eq!(
            read_bounded_line(&mut exact, 8).await.expect("exact record"),
            Some("12345678".to_string())
        );
        assert_eq!(
            read_bounded_line(&mut exact, 8).await.expect("adjacent record"),
            Some("rest".to_string())
        );
        assert_eq!(read_bounded_line(&mut exact, 8).await.expect("eof"), None);

        let mut empty_line = BufReader::new(Cursor::new(b"\nabc\r\n".to_vec()));
        assert_eq!(
            read_bounded_line(&mut empty_line, 8).await.expect("empty line"),
            Some(String::new())
        );
        assert_eq!(
            read_bounded_line(&mut empty_line, 8).await.expect("crlf line"),
            Some("abc".to_string())
        );

        let mut one_over = BufReader::new(Cursor::new(b"123456789\n".to_vec()));
        let err = read_bounded_line(&mut one_over, 8)
            .await
            .expect_err("one byte over must fail");
        assert!(matches!(err, BoundedReadError::Oversized { limit: 8 }));
        let consumed_one_over = one_over.get_ref().position() - one_over.buffer().len() as u64;
        assert_eq!(consumed_one_over, 9);

        let huge = vec![b'x'; 64 * 1024];
        let mut huge_reader = BufReader::new(Cursor::new(huge));
        let err_huge = read_bounded_line(&mut huge_reader, 16)
            .await
            .expect_err("64 KiB payload must abort early");
        assert!(matches!(err_huge, BoundedReadError::Oversized { limit: 16 }));
        let consumed_huge = huge_reader.get_ref().position() - huge_reader.buffer().len() as u64;
        assert_eq!(consumed_huge, 17);
    }

    #[test]
    fn test_classify_pipe_create_error_bounds_access_denied() {
        let denied = std::io::Error::from_raw_os_error(5);
        assert_eq!(
            classify_pipe_create_error(&denied, 0, MAX_PIPE_ACCESS_DENIED_RETRIES, true),
            PipeCreateErrorAction::Retry {
                delay: Duration::from_millis(250),
            }
        );
        assert_eq!(
            classify_pipe_create_error(&denied, 2, MAX_PIPE_ACCESS_DENIED_RETRIES, false),
            PipeCreateErrorAction::Retry {
                delay: Duration::from_millis(250),
            }
        );
        assert_eq!(
            classify_pipe_create_error(
                &denied,
                MAX_PIPE_ACCESS_DENIED_RETRIES,
                MAX_PIPE_ACCESS_DENIED_RETRIES,
                true
            ),
            PipeCreateErrorAction::FatalAccessDenied {
                another_instance_running: true,
            }
        );
        assert_eq!(
            classify_pipe_create_error(
                &denied,
                MAX_PIPE_ACCESS_DENIED_RETRIES,
                MAX_PIPE_ACCESS_DENIED_RETRIES,
                false
            ),
            PipeCreateErrorAction::FatalAccessDenied {
                another_instance_running: false,
            }
        );

        let transient = std::io::Error::new(std::io::ErrorKind::BrokenPipe, "transient");
        assert_eq!(
            classify_pipe_create_error(&transient, 99, MAX_PIPE_ACCESS_DENIED_RETRIES, false),
            PipeCreateErrorAction::Retry {
                delay: Duration::from_millis(500),
            }
        );
    }
}
