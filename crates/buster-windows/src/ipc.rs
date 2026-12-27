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
    #[serde(default)]
    pub rx_bytes: u64,
    #[serde(default)]
    pub tx_bytes: u64,
    #[serde(default)]
    pub rx_bytes_per_sec: u64,
    #[serde(default)]
    pub tx_bytes_per_sec: u64,
    #[serde(default)]
    pub connected_duration_secs: u64,
    #[serde(default)]
    pub telemetry_available: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub tunnel_error: Option<String>,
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
        Self::send_request_to(PIPE_NAME, method, params).await
    }

    /// Same transport for isolated local pipe instances.
    pub async fn send_request_to(pipe: &str, method: &str, params: Option<Value>) -> Result<Value> {
        let mut client_opt = None;
        let mut last_err = None;
        for _ in 0..15 {
            match ClientOptions::new().open(pipe) {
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
        if req_str.len() > MAX_IPC_RECORD_BYTES {
            bail!("IPC request exceeds maximum size of {} bytes", MAX_IPC_RECORD_BYTES);
        }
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

struct ScHandleGuard(windows::Win32::System::Services::SC_HANDLE);

impl Drop for ScHandleGuard {
    fn drop(&mut self) {
        // SAFETY: Only successful SCM opens create guards. Each guard uniquely owns its handle.
        unsafe {
            let _ = windows::Win32::System::Services::CloseServiceHandle(self.0);
        }
    }
}

impl ScHandleGuard {
    fn manager(access: u32) -> Result<Self> {
        // SAFETY: Null machine and database select the local active SCM database.
        unsafe { windows::Win32::System::Services::OpenSCManagerW(None, None, access) }
            .map(Self)
            .context("OpenSCManagerW")
    }

    fn service(&self, access: u32) -> windows::core::Result<Self> {
        let name: Vec<_> = SERVICE_NAME.encode_utf16().chain([0]).collect();
        // SAFETY: The manager and NUL-terminated name live through OpenServiceW.
        unsafe {
            windows::Win32::System::Services::OpenServiceW(
                self.0,
                windows::core::PCWSTR(name.as_ptr()),
                access,
            )
            .map(Self)
        }
    }
}

impl WindowsServiceManager {
    pub fn query_status() -> Result<WindowsServiceState> {
        use windows::Win32::Foundation::ERROR_SERVICE_DOES_NOT_EXIST;
        use windows::Win32::System::Services::*;

        let manager = ScHandleGuard::manager(SC_MANAGER_CONNECT)?;
        let service = match manager.service(SERVICE_QUERY_STATUS) {
            Ok(service) => service,
            Err(e) if e.code() == ERROR_SERVICE_DOES_NOT_EXIST.to_hresult() => {
                return Ok(WindowsServiceState::NotInstalled);
            }
            Err(e) => return Err(e).context("OpenServiceW(query)"),
        };
        let mut status = SERVICE_STATUS::default();
        // SAFETY: The service handle and status output are valid for this synchronous query.
        unsafe { QueryServiceStatus(service.0, &mut status) }.context("QueryServiceStatus")?;
        Ok(match status.dwCurrentState {
            SERVICE_RUNNING => WindowsServiceState::Running,
            SERVICE_STOPPED => WindowsServiceState::Stopped,
            SERVICE_START_PENDING => WindowsServiceState::StartPending,
            SERVICE_STOP_PENDING => WindowsServiceState::StopPending,
            other => WindowsServiceState::Other(other.0),
        })
    }

    /// Installs the BusterVPNService Windows Service.
    pub fn install_service(exe_path: &Path) -> Result<()> {
        use windows::Win32::System::Services::*;

        let exe_str = exe_path.to_string_lossy().to_string();
        let bin_path = format!("\"{}\"", exe_str);

        // SAFETY: All UTF-16 string pointers stay alive across CreateServiceW and opened SCM/service handles are closed before returning.
        unsafe {
            let scm = ScHandleGuard::manager(SC_MANAGER_CREATE_SERVICE)?;
            let name_w: Vec<u16> = SERVICE_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let display_w: Vec<u16> = SERVICE_DISPLAY_NAME.encode_utf16().chain(std::iter::once(0)).collect();
            let path_w: Vec<u16> = bin_path.encode_utf16().chain(std::iter::once(0)).collect();

            let _service = ScHandleGuard(
                CreateServiceW(
                    scm.0,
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
                )
                .context("CreateServiceW")?,
            );
            Ok(())
        }
    }

    pub fn uninstall_service() -> Result<()> {
        use windows::Win32::System::Services::*;
        Self::stop_service()?;
        let manager = ScHandleGuard::manager(SC_MANAGER_CONNECT)?;
        let service = manager
            .service(0x00010000)
            .context("OpenServiceW(delete)")?;
        // SAFETY: The guard owns the handle opened with DELETE access.
        unsafe { DeleteService(service.0) }.context("DeleteService")
    }

    pub fn start_service() -> Result<()> {
        use windows::Win32::System::Services::*;
        let manager = ScHandleGuard::manager(SC_MANAGER_CONNECT)?;
        let service = manager
            .service(SERVICE_START)
            .context("OpenServiceW(start)")?;
        // SAFETY: The service guard stays alive and there are no argument pointers.
        unsafe { StartServiceW(service.0, None) }.context("StartServiceW")
    }

    pub fn restart_service() -> Result<()> {
        Self::stop_service()?;
        let deadline = std::time::Instant::now() + Duration::from_secs(15);
        loop {
            match Self::query_status()? {
                WindowsServiceState::Stopped => return Self::start_service(),
                WindowsServiceState::NotInstalled => bail!("BusterVPNService is not installed"),
                _ if std::time::Instant::now() >= deadline => bail!("BusterVPNService stop timed out"),
                _ => std::thread::sleep(Duration::from_millis(250)),
            }
        }
    }

    pub fn stop_service() -> Result<()> {
        use windows::Win32::Foundation::{ERROR_SERVICE_DOES_NOT_EXIST, ERROR_SERVICE_NOT_ACTIVE};
        use windows::Win32::System::Services::*;

        let manager = ScHandleGuard::manager(SC_MANAGER_CONNECT)?;
        let service = match manager.service(SERVICE_STOP) {
            Ok(service) => service,
            Err(e) if e.code() == ERROR_SERVICE_DOES_NOT_EXIST.to_hresult() => return Ok(()),
            Err(e) => return Err(e).context("OpenServiceW(stop)"),
        };
        let mut status = SERVICE_STATUS::default();
        // SAFETY: The guard owns the handle, and status is writable until ControlService returns.
        match unsafe { ControlService(service.0, SERVICE_CONTROL_STOP, &mut status) } {
            Err(e) if e.code() == ERROR_SERVICE_NOT_ACTIVE.to_hresult() => Ok(()),
            result => result.context("ControlService(STOP)"),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    #[test]
    fn legacy_status_defaults_to_unavailable_telemetry() {
        let report: ServiceStatusReport = serde_json::from_value(serde_json::json!({
            "status":"connected","active_profile":"test","connected_at":null,"core_pid":null,
            "tun_enabled":true,"kill_switch":false,"auto_connect_on_boot":false
        })).unwrap();
        assert!(!report.telemetry_available);
        assert_eq!([report.rx_bytes, report.tx_bytes, report.rx_bytes_per_sec,
                    report.tx_bytes_per_sec, report.connected_duration_secs], [0; 5]);
    }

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
