use std::ffi::OsString;
use std::path::PathBuf;
use std::sync::Arc;
use std::time::Duration;
use anyhow::{bail, Context, Result};
use chrono::Utc;
use serde_json::json;
use tokio::io::{AsyncWriteExt, BufReader};
use tokio::net::windows::named_pipe::NamedPipeServer;
use tokio::sync::{watch, Mutex};
use tracing::{error, info, warn};

use buster_core::models::ConnectionStatus;
use buster_windows::ipc::{
    classify_pipe_create_error, create_ipc_pipe_server, is_pipe_server_reachable,
    read_bounded_line, BoundedReadError, ConnectTunnelParams, IpcRequest, IpcResponse,
    PipeCreateErrorAction, ServiceConfig, ServiceStatusReport, MAX_IPC_RECORD_BYTES,
    MAX_PIPE_ACCESS_DENIED_RETRIES, PIPE_NAME, SERVICE_NAME,
};

use buster_windows::{
    add_server_bypass_route, apply_dns_servers, dismantle_wintun_adapter, find_physical_gateway,
    remove_server_bypass_route, resolve_server_ipv4, sync_runtime_assets, wait_for_sidecar_ready,
    CoreProcessManager, FirewallKillSwitch, LogLevel, LogLine, LogStream, SafeJobObject,
    SessionJournal, TunBypassRoute,
};

mod traffic;

#[derive(Default)]
struct ServiceState {
    status: ConnectionStatus,
    active_profile: Option<String>,
    connected_at: Option<chrono::DateTime<Utc>>,
    core_process: Option<CoreProcessManager>,
    sidecar_process: Option<CoreProcessManager>,
    active_bypass_route: Option<TunBypassRoute>,
    recent_logs: Vec<LogLine>,
    tun_enabled: bool,
    kill_switch_enabled: bool,
    http_port: Option<u16>,
    auto_connect_on_boot: bool,
    last_connect_params: Option<ConnectTunnelParams>,
    session_id: u64,
    traffic: traffic::SessionTraffic,
    cancel: Option<watch::Sender<()>>,
}

impl ServiceState {
    fn snapshot(&self) -> ServiceConfig {
        ServiceConfig {
            auto_connect_on_boot: self.auto_connect_on_boot,
            last_connect_params: self.last_connect_params.clone(),
        }
    }

    fn boot_params(&self) -> Option<ConnectTunnelParams> {
        if self.session_id == 0 && self.auto_connect_on_boot {
            self.last_connect_params.clone()
        } else {
            None
        }
    }

    fn begin_session(&mut self) -> Result<(u64, watch::Receiver<()>)> {
        self.session_id = self
            .session_id
            .checked_add(1)
            .context("Session ID exhausted")?;
        let (tx, rx) = watch::channel(());
        self.traffic = Default::default();
        self.cancel = Some(tx);
        Ok((self.session_id, rx))
    }

    fn cancel_session(&mut self) {
        // Dropping the sole sender wakes all subscribers, including late waiters.
        self.traffic = Default::default();
        self.cancel.take();
    }

    fn is_current(&self, id: u64) -> bool {
        self.session_id == id && self.cancel.is_some()
    }
}

#[derive(Clone)]
struct ServiceContext {
    transition: Arc<Mutex<()>>,
    program_data_dir: PathBuf,
    state: Arc<Mutex<ServiceState>>,
    kill_switch: Arc<FirewallKillSwitch>,
    session_journal: Arc<SessionJournal>,
    stop: watch::Sender<bool>,
}

impl ServiceContext {
    fn new(program_data_dir: PathBuf) -> Self {
        let kill_switch = Arc::new(FirewallKillSwitch::new(
            program_data_dir.join("killswitch_journal.json"),
        ));
        let session_journal = Arc::new(SessionJournal::new(
            program_data_dir.join("session.json"),
        ));

        Self {
            program_data_dir,
            state: Arc::new(Mutex::new(ServiceState::default())),
            kill_switch,
            session_journal,
            transition: Arc::new(Mutex::new(())),
            stop: watch::channel(false).0,
        }
    }

    fn config_file(&self) -> PathBuf {
        self.program_data_dir.join("service_config.json")
    }

    async fn load_config(&self) -> ServiceConfig {
        let path = self.config_file();
        if path.is_file() {
            if let Ok(bytes) = tokio::fs::read(&path).await {
                if let Ok(cfg) = serde_json::from_slice::<ServiceConfig>(&bytes) {
                    return cfg;
                }
            }
        }
        ServiceConfig::default()
    }

    async fn save_config(&self, cfg: &ServiceConfig) -> Result<()> {
        let path = self.config_file();
        let json = serde_json::to_vec_pretty(cfg)?;
        let temp = path.with_extension("json.tmp");
        let result = async {
            let mut file = tokio::fs::File::create(&temp).await?;
            file.write_all(&json).await?;
            file.flush().await?;
            file.sync_all().await?;
            drop(file);
            tokio::fs::rename(&temp, &path).await
        }
        .await;
        if let Err(e) = result {
            let _ = tokio::fs::remove_file(&temp).await;
            return Err(e).with_context(|| format!("Save {}", path.display()));
        }
        Ok(())
    }

    async fn startup_recovery(&self) {
        info!("Running startup recovery for BusterVPNService...");
        if let Err(e) = SessionJournal::recover_all_crash_state(&self.program_data_dir) {
            warn!("Startup journal recovery: {e}");
        }

        if let Err(e) = dismantle_wintun_adapter(None) {
            warn!("Startup network cleanup: {e}");
        }

        let cfg = self.load_config().await;
        let mut st = self.state.lock().await;
        st.auto_connect_on_boot = cfg.auto_connect_on_boot;
        st.last_connect_params = cfg.last_connect_params;
    }

    async fn auto_connect(&self) -> Result<()> {
        let _transition = self.transition.lock().await;
        let params = self.state.lock().await.boot_params();
        if let Some(params) = params {
            self.connect_locked(params).await?;
        }
        Ok(())
    }

    async fn do_connect(&self, params: ConnectTunnelParams) -> Result<()> {
        let _transition = self.transition.lock().await;
        self.connect_locked(params).await
    }

    async fn connect_locked(&self, params: ConnectTunnelParams) -> Result<()> {
        if *self.stop.borrow() {
            bail!("Service is stopping");
        }
        let status = self.state.lock().await.status;
        if status != ConnectionStatus::Disconnected {
            self.cleanup_tunnel_resources(ConnectionStatus::Disconnected)
                .await?;
        }
        let (session_id, cancel_rx) = {
            let mut st = self.state.lock().await;
            let session = st.begin_session()?;
            st.status = ConnectionStatus::Connecting;
            st.active_profile = Some(params.profile_name.clone());
            session
        };

        if let Err(e) = self.execute_connect(&params, session_id).await {
            if let Err(cleanup) = self
                .cleanup_tunnel_resources(ConnectionStatus::Disconnected)
                .await
            {
                bail!("Connect failed: {e:#}; cleanup: {cleanup:#}");
            }
            return Err(e);
        }

        let mut st = self.state.lock().await;
        st.status = ConnectionStatus::Connected;
        st.connected_at = Some(Utc::now());
        st.traffic.connect(std::time::Instant::now());
        st.tun_enabled = params.tun_enabled;
        st.kill_switch_enabled = params.kill_switch;
        st.http_port = params.http_port;
        self.start_session_tasks(&params, session_id, cancel_rx);
        let previous = st.last_connect_params.replace(params);
        let cfg = st.snapshot();
        drop(st);
        if let Err(e) = self.save_config(&cfg).await {
            self.state.lock().await.last_connect_params = previous;
            if let Err(cleanup) = self
                .cleanup_tunnel_resources(ConnectionStatus::Disconnected)
                .await
            {
                bail!("Save session failed: {e:#}; cleanup: {cleanup:#}");
            }
            return Err(e);
        }
        Ok(())
    }

    async fn set_auto_connect(&self, enabled: bool) -> Result<()> {
        let _transition = self.transition.lock().await;
        let st = self.state.lock().await;
        let mut cfg = st.snapshot();
        cfg.auto_connect_on_boot = enabled;
        drop(st);
        self.save_config(&cfg).await?;
        self.state.lock().await.auto_connect_on_boot = enabled;
        Ok(())
    }

    async fn execute_connect(&self, params: &ConnectTunnelParams, session_id: u64) -> Result<()> {
        let runtime_dir = self.program_data_dir.join("runtime");
        tokio::fs::create_dir_all(&runtime_dir).await?;

        // 1. Resolve server host & bypass routes (resolve_server_ipv4 flushes DNS cache first)
        let server_host = &params.server_host;
        let server_ips = match resolve_server_ipv4(server_host) {
            Ok(ips) => ips,
            Err(e) => {
                if !params.server_ips.is_empty() {
                    params.server_ips.clone()
                } else if params.tun_enabled || params.kill_switch {
                    return Err(e).with_context(|| {
                        format!("Failed to resolve server hostname '{}'", server_host)
                    });
                } else {
                    Vec::new()
                }
            }
        };

        if params.tun_enabled {
            let gateway = find_physical_gateway()
                .context("Failed to find physical gateway for TUN bypass route")?;
            let route = add_server_bypass_route(server_host, Some(&gateway))
                .context("Failed to add server bypass route")?;
            let mut st = self.state.lock().await;
            st.active_bypass_route = Some(route);
        }

        // 2. Write core config
        let config_path = runtime_dir.join(&params.config_filename);
        tokio::fs::write(&config_path, &params.config_content).await?;
        let abs_config = config_path.canonicalize().unwrap_or(config_path);
        let abs_config_str = {
            let s = abs_config.to_string_lossy().to_string();
            s.strip_prefix(r"\\?\").unwrap_or(&s).to_string()
        };

        // 3. Synchronize runtime assets into the service runtime directory
        let mut extra_search_dirs = Vec::new();
        if let Some(ref dir) = params.cores_dir {
            extra_search_dirs.push(PathBuf::from(dir));
        }

        let sync_dir = runtime_dir.clone();
        tokio::task::spawn_blocking(move || sync_runtime_assets(&sync_dir, &extra_search_dirs))
            .await
            .context("Runtime sync worker")?
            .context("Failed to synchronize runtime assets")?;

        let core_exe = runtime_dir.join("sing-box.exe");
        let working_dir = runtime_dir.clone();

        if !core_exe.is_file() {
            bail!("Core binary 'sing-box.exe' not found at {}", core_exe.display());
        }

        // 4. Dismantle stale Wintun if TUN enabled
        if params.tun_enabled {
            tokio::task::spawn_blocking(|| dismantle_wintun_adapter(None))
                .await
                .context("Stale adapter cleanup worker")?
                .context("Stale adapter cleanup")?;
        }

        // Ensure config path passed via args is canonical absolute path
        let mut core_args = params.core_args.clone();
        if let Some(pos) = core_args.iter().position(|a| a == "-c") {
            if pos + 1 < core_args.len() {
                core_args[pos + 1] = abs_config_str;
            }
        }

        // 5. Spawn core bound to SafeJobObject with working_dir set to runtime_dir
        let job = Arc::new(SafeJobObject::new().context("Failed to create SafeJobObject")?);

        // 5a. If sidecar config is present, fail fast if xray.exe is missing and verify port readiness before starting sing-box.exe
        let mut sidecar_exe_path: Option<PathBuf> = None;
        if let Some(ref sidecar_cfg) = params.sidecar_config {
            let xray_exe = runtime_dir.join("xray.exe");
            if !xray_exe.is_file() {
                bail!("xray.exe missing in runtime directory");
            }
            sidecar_exe_path = Some(xray_exe.clone());

            let sidecar_port = serde_json::from_str::<serde_json::Value>(sidecar_cfg)
                .ok()
                .and_then(|v| v["inbounds"][0]["port"].as_u64())
                .and_then(|p| u16::try_from(p).ok())
                .context("Sidecar config is missing a valid inbounds[0].port")?;

            let sidecar_filename = params
                .sidecar_filename
                .as_deref()
                .unwrap_or("xray_detour_config.json");
            let sidecar_config_path = runtime_dir.join(sidecar_filename);
            tokio::fs::write(&sidecar_config_path, sidecar_cfg)
                .await
                .with_context(|| format!("Failed to write sidecar config to {}", sidecar_config_path.display()))?;

            let abs_sidecar_cfg = sidecar_config_path.canonicalize().unwrap_or(sidecar_config_path);
            let abs_sidecar_str = {
                let s = abs_sidecar_cfg.to_string_lossy().to_string();
                s.strip_prefix(r"\\?\").unwrap_or(&s).to_string()
            };

            let mut sidecar_args = params.sidecar_args.clone().unwrap_or_else(|| {
                vec!["run".to_string(), "-c".to_string(), abs_sidecar_str.clone()]
            });
            if let Some(pos) = sidecar_args.iter().position(|a| a == "-c") {
                if pos + 1 < sidecar_args.len() {
                    sidecar_args[pos + 1] = abs_sidecar_str;
                }
            }

            let mut sc = CoreProcessManager::spawn_core_with_workdir(
                &xray_exe,
                sidecar_args,
                job.clone(),
                &runtime_dir,
            )
            .context("Failed to spawn xray.exe sidecar detour")?;

            let sc_pid = sc.pid();
            let (sc_tx, mut sc_rx) = tokio::sync::mpsc::channel::<LogLine>(200);
            sc.start_log_streaming(sc_tx);

            let state_clone = self.state.clone();
            tokio::spawn(async move {
                while let Some(line) = sc_rx.recv().await {
                    let mut st = state_clone.lock().await;
                    if !st.is_current(session_id) {
                        break;
                    }
                    if st.recent_logs.len() >= 400 {
                        st.recent_logs.remove(0);
                    }
                    st.recent_logs.push(line);
                }
            });

            let ready = wait_for_sidecar_ready(&mut sc, sidecar_port).await;
            self.state.lock().await.sidecar_process = Some(sc);
            ready.context("xray.exe sidecar failed readiness check")?;
            self.session_journal.record(sc_pid, &xray_exe)?;
        }

        let mut core = CoreProcessManager::spawn_core_with_workdir(&core_exe, core_args, job, &working_dir)
            .with_context(|| format!("Failed to spawn core process at {}", core_exe.display()))?;

        let pid = core.pid();
        let (tx, mut rx) = tokio::sync::mpsc::channel::<LogLine>(200);
        core.start_log_streaming(tx);
        self.state.lock().await.core_process = Some(core);
        self.session_journal.record(pid, &core_exe)?;

        if params.kill_switch {
            self.kill_switch
                .enable_with_sidecar(Some(&core_exe), sidecar_exe_path.as_deref(), &server_ips)
                .context("Failed to activate Windows Firewall Kill Switch")?;
        }

        let state = self.state.clone();
        tokio::spawn(async move {
            while let Some(line) = rx.recv().await {
                let mut st = state.lock().await;
                if !st.is_current(session_id) {
                    break;
                }
                if st.recent_logs.len() >= 400 {
                    st.recent_logs.remove(0);
                }
                st.recent_logs.push(line);
            }
        });
        Ok(())
    }

    fn start_session_tasks(
        &self,
        params: &ConnectTunnelParams,
        session_id: u64,
        mut cancel: watch::Receiver<()>,
    ) {
        if params.tun_enabled {
            tokio::spawn(traffic::sample_session(self.state.clone(), session_id, cancel.clone()));
        }
        if params.tun_enabled && !params.dns_servers.is_empty() {
            let dns_list = params.dns_servers.clone();
            let ctx = self.clone();
            let mut dns_cancel = cancel.clone();
            tokio::spawn(async move {
                for attempt in 1..=5 {
                    tokio::select! {
                        _ = dns_cancel.changed() => return,
                        _ = tokio::time::sleep(Duration::from_millis(400)) => {}
                    }
                    // Hold the transition until netsh exits, including when disconnect is queued.
                    let _transition = tokio::select! {
                        _ = dns_cancel.changed() => return,
                        guard = ctx.transition.lock() => guard,
                    };
                    if !ctx.state.lock().await.is_current(session_id) {
                        return;
                    }
                    let servers = dns_list.clone();
                    let result = tokio::task::spawn_blocking(move || {
                        apply_dns_servers("BusterVPN_TUN", &servers)
                    })
                    .await;
                    let result = match result {
                        Ok(result) => result,
                        Err(e) => {
                            warn!("DNS worker failed: {e}");
                            return;
                        }
                    };
                    match result {
                        Ok(true) => {
                            info!("Configured DNS on BusterVPN_TUN in background service (attempt {})", attempt);
                            break;
                        }
                        Ok(false) => {}
                        Err(e) => {
                            warn!("DNS config attempt {}: {}", attempt, e);
                        }
                    }
                }
            });
        }

        let watchdog_ctx = self.clone();
        tokio::spawn(async move {
            loop {
                tokio::select! {
                    _ = cancel.changed() => return,
                    _ = tokio::time::sleep(Duration::from_secs(1)) => {}
                }
                let _transition = tokio::select! {
                    _ = cancel.changed() => return,
                    guard = watchdog_ctx.transition.lock() => guard,
                };
                let crash_report: Option<(String, String)> = {
                    let mut st = watchdog_ctx.state.lock().await;
                    if !st.is_current(session_id) || st.status != ConnectionStatus::Connected {
                        return;
                    }

                    let mut crashed: Option<(String, String)> = None;
                    if let Some(ref mut core) = st.core_process {
                        match core.try_wait() {
                            Ok(Some(status)) => {
                                crashed = Some((
                                    format!("sing-box.exe (PID {}) exited unexpectedly with {}", core.pid(), status),
                                    core.recent_stderr(),
                                ));
                            }
                            Ok(None) => {}
                            Err(e) => {
                                crashed = Some((
                                    format!("sing-box.exe (PID {}) handle check failed: {}", core.pid(), e),
                                    core.recent_stderr(),
                                ));
                            }
                        }
                    }
                    if crashed.is_none() {
                        if let Some(ref mut sidecar) = st.sidecar_process {
                            match sidecar.try_wait() {
                                Ok(Some(status)) => {
                                    crashed = Some((
                                        format!("xray.exe (PID {}) exited unexpectedly with {}", sidecar.pid(), status),
                                        sidecar.recent_stderr(),
                                    ));
                                }
                                Ok(None) => {}
                                Err(e) => {
                                    crashed = Some((
                                        format!("xray.exe (PID {}) handle check failed: {}", sidecar.pid(), e),
                                        sidecar.recent_stderr(),
                                    ));
                                }
                            }
                        }
                    }

                    if let Some((ref reason, ref stderr)) = crashed {
                        if st.recent_logs.len() >= 400 {
                            st.recent_logs.remove(0);
                        }
                        let msg = if stderr.is_empty() {
                            reason.clone()
                        } else {
                            format!("{} | stderr: {}", reason, stderr)
                        };
                        st.recent_logs.push(LogLine {
                            timestamp: Utc::now(),
                            level: LogLevel::Error,
                            stream: LogStream::Stderr,
                            text: msg,
                        });
                    }
                    crashed
                };

                if let Some((reason, stderr)) = crash_report {
                    if stderr.is_empty() {
                        error!("{}", reason);
                    } else {
                        error!("{} | stderr: {}", reason, stderr);
                    }
                    if let Err(e) = watchdog_ctx
                        .cleanup_tunnel_resources(ConnectionStatus::Error)
                        .await
                    {
                        error!("Watchdog cleanup failed: {e:#}");
                    }
                    break;
                }
            }
        });
    }

    // All callers hold transition. Status reads never wait for OS teardown.
    async fn cleanup_tunnel_resources(&self, target: ConnectionStatus) -> Result<()> {
        let mut st = self.state.lock().await;
        st.cancel_session();
        st.status = ConnectionStatus::Disconnecting;
        let mut core = st.core_process.take();
        let mut sidecar = st.sidecar_process.take();
        let route = st.active_bypass_route.take();
        let ks_active = st.kill_switch_enabled;
        drop(st);

        let mut errors = Vec::new();
        for (name, child) in [("sing-box", &mut core), ("xray", &mut sidecar)] {
            if let Some(child) = child {
                if let Err(e) = child.terminate().await {
                    errors.push(format!("{name}: {e}"));
                }
            }
        }
        drop((core, sidecar));
        if errors.is_empty() {
            if let Err(e) = self.session_journal.clear() {
                errors.push(format!("Session journal: {e}"));
            }
        }

        let fw = self.kill_switch.clone();
        let restore = target == ConnectionStatus::Disconnected;
        let result = tokio::task::spawn_blocking(move || {
            let mut failures = Vec::new();
            let mut retry_route = None;
            if let Some(route) = route {
                if let Err(e) = remove_server_bypass_route(&route) {
                    failures.push(format!("Bypass routes: {e}"));
                    retry_route = Some(route);
                }
            }
            if let Err(e) = dismantle_wintun_adapter(None) {
                failures.push(format!("TUN teardown: {e}"));
            }
            let mut ks_remaining = ks_active;
            if restore {
                let result = if ks_active {
                    fw.disable()
                } else {
                    fw.recover_if_needed().map(|_| ())
                };
                match result {
                    Ok(()) => ks_remaining = false,
                    Err(e) => {
                        ks_remaining = true;
                        failures.push(format!("Kill Switch: {e}"));
                    }
                }
            }
            (failures, retry_route, ks_remaining)
        })
        .await;

        let mut st = self.state.lock().await;
        match result {
            Ok((failures, retry_route, ks_remaining)) => {
                errors.extend(failures);
                st.active_bypass_route = retry_route;
                st.kill_switch_enabled = ks_remaining;
            }
            Err(e) => errors.push(format!("Network cleanup task: {e}")),
        }
        st.active_profile = None;
        st.connected_at = None;
        st.tun_enabled = false;
        st.http_port = None;
        if !errors.is_empty() {
            st.status = ConnectionStatus::Error;
            bail!("{}", errors.join("; "));
        }
        st.status = target;
        Ok(())
    }

    async fn do_disconnect(&self) -> Result<()> {
        let _transition = self.transition.lock().await;
        // An explicit disconnect also supersedes any delayed connect-on-boot.
        let mut st = self.state.lock().await;
        st.session_id = st.session_id.saturating_add(1);
        drop(st);
        self.cleanup_tunnel_resources(ConnectionStatus::Disconnected)
            .await
    }

    async fn handle_ipc(&self, req: IpcRequest) -> IpcResponse {
        match req.method.as_str() {
            "Ping" => IpcResponse {
                id: req.id,
                result: Some(json!("Pong")),
                error: None,
            },
            "GetStatus" => {
                let st = self.state.lock().await;
                let report = ServiceStatusReport {
                    status: st.status,
                    active_profile: st.active_profile.clone(),
                    connected_at: st.connected_at,
                    core_pid: st.core_process.as_ref().map(|c| c.pid()),
                    tun_enabled: st.tun_enabled,
                    kill_switch: st.kill_switch_enabled,
                    auto_connect_on_boot: st.auto_connect_on_boot,
                    http_port: st.http_port,
                    rx_bytes: st.traffic.rx_bytes,
                    tx_bytes: st.traffic.tx_bytes,
                    rx_bytes_per_sec: st.traffic.rx_rate,
                    tx_bytes_per_sec: st.traffic.tx_rate,
                    connected_duration_secs: st.traffic.duration(std::time::Instant::now()),
                    telemetry_available: st.traffic.available(),
                };
                IpcResponse {
                    id: req.id,
                    result: serde_json::to_value(report).ok(),
                    error: None,
                }
            }
            "ConnectTunnel" => {
                let params = match req.params {
                    Some(val) => match serde_json::from_value::<ConnectTunnelParams>(val) {
                        Ok(p) => p,
                        Err(e) => {
                            return IpcResponse {
                                id: req.id,
                                result: None,
                                error: Some(format!("Invalid connect params: {}", e)),
                            };
                        }
                    },
                    None => {
                        return IpcResponse {
                            id: req.id,
                            result: None,
                            error: Some("Missing connect params".to_string()),
                        };
                    }
                };

                match self.do_connect(params).await {
                    Ok(_) => IpcResponse {
                        id: req.id,
                        result: Some(json!({"success": true})),
                        error: None,
                    },
                    Err(e) => IpcResponse {
                        id: req.id,
                        result: None,
                        error: Some(format!("{:#}", e)),
                    },
                }
            }
            "DisconnectTunnel" => match self.do_disconnect().await {
                Ok(()) => IpcResponse {
                    id: req.id,
                    result: Some(json!({"success": true})),
                    error: None,
                },
                Err(e) => IpcResponse {
                    id: req.id,
                    result: None,
                    error: Some(format!("Disconnect failed: {e:#}")),
                },
            },
            "GetLogs" => {
                let st = self.state.lock().await;
                let logs = st.recent_logs.clone();
                IpcResponse {
                    id: req.id,
                    result: serde_json::to_value(logs).ok(),
                    error: None,
                }
            }
            "SetAutoConnectOnBoot" => {
                let enabled = req.params.and_then(|v| v.as_bool()).unwrap_or(false);
                if let Err(e) = self.set_auto_connect(enabled).await {
                    return IpcResponse {
                        id: req.id,
                        result: None,
                        error: Some(format!("{e:#}")),
                    };
                }

                IpcResponse {
                    id: req.id,
                    result: Some(json!({"auto_connect_on_boot": enabled})),
                    error: None,
                }
            }
            "GetServiceConfig" => {
                let cfg = self.load_config().await;
                IpcResponse {
                    id: req.id,
                    result: serde_json::to_value(cfg).ok(),
                    error: None,
                }
            }
            "StopService" => {
                info!("IPC request: StopService received");
                self.stop.send_replace(true);
                IpcResponse {
                    id: req.id,
                    result: Some(json!({"stopping": true})),
                    error: None,
                }
            }
            unknown => IpcResponse {
                id: req.id,
                result: None,
                error: Some(format!("Unknown method: {}", unknown)),
            },
        }
    }
}

async fn run_ipc_server(ctx: ServiceContext, ready: impl FnOnce() -> Result<()>) -> Result<()> {
    let mut on_ready = Some(ready);
    info!("Starting IPC server on named pipe {}", PIPE_NAME);

    let startup_deadline = tokio::time::Instant::now() + Duration::from_secs(15);
    let mut first = true;
    let mut consecutive_access_denied: u32 = 0;

    loop {
        let server = match create_ipc_pipe_server(PIPE_NAME, first) {
            Ok(s) => {
                first = false;
                consecutive_access_denied = 0;
                s
            }
            Err(e) => {
                if first && tokio::time::Instant::now() >= startup_deadline {
                    return Err(e).context("IPC listener startup timed out");
                }
                let another_instance = is_pipe_server_reachable().await;
                match classify_pipe_create_error(
                    &e,
                    consecutive_access_denied,
                    MAX_PIPE_ACCESS_DENIED_RETRIES,
                    another_instance,
                ) {
                    PipeCreateErrorAction::FatalAccessDenied {
                        another_instance_running,
                    } => {
                        let detail = if another_instance_running {
                            format!(
                                "Another BusterVPNService instance is already holding {} — stop it with 'sc.exe stop BusterVPNService' first, or run as Administrator if permission was denied ({})",
                                PIPE_NAME, e
                            )
                        } else {
                            format!(
                                "Access denied creating named pipe {} — another BusterVPNService instance may hold it ('sc.exe stop BusterVPNService'), or run as Administrator ({})",
                                PIPE_NAME, e
                            )
                        };
                        error!("{}", detail);
                        bail!("{}", detail);
                    }
                    PipeCreateErrorAction::Retry { delay } => {
                        if e.raw_os_error() == Some(5)
                            || e.kind() == std::io::ErrorKind::PermissionDenied
                        {
                            consecutive_access_denied += 1;
                            warn!(
                                "Failed to create named pipe {} (attempt {}/{}): {}",
                                PIPE_NAME,
                                consecutive_access_denied,
                                MAX_PIPE_ACCESS_DENIED_RETRIES,
                                e
                            );
                        } else {
                            error!("Failed to create named pipe {}: {}", PIPE_NAME, e);
                        }
                        tokio::time::sleep(delay).await;
                        continue;
                    }
                }
            }
        };

        if let Some(ready) = on_ready.take() {
            ready()?;
            let boot = ctx.clone();
            tokio::spawn(async move {
                tokio::time::sleep(Duration::from_millis(1500)).await;
                if let Err(e) = boot.auto_connect().await {
                    error!("Auto-connect failed: {e:#}");
                }
            });
        }
        match server.connect().await {
            Ok(()) => {
                tokio::spawn(handle_client_connection(server, ctx.clone()));
            }
            Err(e) => warn!("Pipe connection failed: {e}"),
        }
    }
}

async fn handle_client_connection(server: NamedPipeServer, ctx: ServiceContext) {
    let (reader, mut writer) = tokio::io::split(server);
    let mut buf_reader = BufReader::new(reader);

    loop {
        let read_res = tokio::time::timeout(
            Duration::from_secs(30),
            read_bounded_line(&mut buf_reader, MAX_IPC_RECORD_BYTES),
        )
        .await;

        let line = match read_res {
            Ok(Ok(Some(l))) => l,
            Ok(Ok(None)) => break,
            Ok(Err(BoundedReadError::Oversized { limit })) => {
                let err_resp = IpcResponse {
                    id: 0,
                    result: None,
                    error: Some(format!("IPC request exceeds maximum size of {} bytes", limit)),
                };
                if let Ok(mut resp_str) = serde_json::to_string(&err_resp) {
                    resp_str.push('\n');
                    let _ = writer.write_all(resp_str.as_bytes()).await;
                    let _ = writer.flush().await;
                }
                break;
            }
            Ok(Err(_)) | Err(_) => break,
        };

        let trimmed = line.trim();
        if !trimmed.is_empty() {
            let req: Result<IpcRequest, _> = serde_json::from_str(trimmed);
            let resp = match req {
                Ok(r) => ctx.handle_ipc(r).await,
                Err(e) => IpcResponse {
                    id: 0,
                    result: None,
                    error: Some(format!("Invalid JSON request: {}", e)),
                },
            };

            if let Ok(mut resp_str) = serde_json::to_string(&resp) {
                resp_str.push('\n');
                if let Err(e) = writer.write_all(resp_str.as_bytes()).await {
                    warn!("Failed to write IPC response: {}", e);
                    break;
                }
                let _ = writer.flush().await;
            }
        }
    }
}

async fn async_main(
    stop: watch::Sender<bool>,
    is_console: bool,
    ready: impl FnOnce() -> Result<()>,
) -> Result<()> {
    if is_pipe_server_reachable().await {
        let msg = format!(
            "Another BusterVPNService instance is already holding {} — stop it with 'sc.exe stop BusterVPNService' first, or run as Administrator if permission was denied",
            PIPE_NAME
        );
        error!("{}", msg);
        bail!("{}", msg);
    }

    if is_console {
        let stop_clone = stop.clone();
        tokio::spawn(async move {
            if let Ok(()) = tokio::signal::ctrl_c().await {
                info!("Ctrl-C received, stopping service...");
                stop_clone.send_replace(true);
            }
        });
    }

    let base_dir = buster_core::assets::service_data_dir();
    tokio::fs::create_dir_all(&base_dir).await?;

    let mut ctx = ServiceContext::new(base_dir);
    ctx.stop = stop.clone();
    ctx.startup_recovery().await;
    let mut stopping = stop.subscribe();
    let result = tokio::select! {
        biased;
        _ = stopping.wait_for(|requested| *requested) => Ok(()),
        result = run_ipc_server(ctx.clone(), ready) => result,
    };
    stop.send_replace(true);
    let cleanup = ctx.do_disconnect().await;
    match (result, cleanup) {
        (Err(server), Err(teardown)) => bail!("IPC: {server:#}; shutdown: {teardown:#}"),
        (server, teardown) => server.and(teardown),
    }
}

fn main() -> Result<()> {
    let args: Vec<String> = std::env::args().collect();
    let is_console = args.iter().any(|a| a == "--console");

    let guard = if is_console {
        let (non_blocking, guard) = tracing_appender::non_blocking(std::io::stdout());
        tracing_subscriber::fmt()
            .with_env_filter("info")
            .with_writer(non_blocking)
            .init();
        Some(guard)
    } else {
        let log_dir = buster_core::assets::service_data_dir().join("logs");
        let _ = std::fs::create_dir_all(&log_dir);
        let file_appender = tracing_appender::rolling::daily(&log_dir, "service.log");
        let (non_blocking, guard) = tracing_appender::non_blocking(file_appender);
        tracing_subscriber::fmt()
            .with_env_filter("info")
            .with_writer(non_blocking)
            .init();
        Some(guard)
    };

    info!("BusterVPNService starting (version {})", env!("CARGO_PKG_VERSION"));

    if is_console {
        info!("Running in interactive console mode (--console)");
        let rt = tokio::runtime::Builder::new_multi_thread()
            .enable_all()
            .build()
            .context("Failed to build Tokio multi-threaded runtime for console mode")?;
        let stop_notify = watch::channel(false).0;

        let res = rt.block_on(async_main(stop_notify, true, || Ok(())));
        drop(guard);
        return res;
    }

    // Attempt to run as Windows Service via service_dispatcher
    let run_res = windows_service::service_dispatcher::start(SERVICE_NAME, ffi_service_main);
    if let Err(e) = run_res {
        // If 1063 (ERROR_FAILED_SERVICE_CONTROLLER_CONNECT), fallback to console mode
        warn!("Service dispatcher failed (not launched by SCM): {}. Falling back to console mode.", e);
        let rt = tokio::runtime::Builder::new_multi_thread()
            .enable_all()
            .build()
            .context("Failed to build Tokio multi-threaded runtime for fallback mode")?;
        let stop_notify = watch::channel(false).0;
        let res = rt.block_on(async_main(stop_notify, true, || Ok(())));
        drop(guard);
        return res;
    }

    drop(guard);
    Ok(())
}

windows_service::define_windows_service!(ffi_service_main, my_service_main);

fn my_service_main(_arguments: Vec<OsString>) {
    use windows_service::service::{
        ServiceControl, ServiceControlAccept, ServiceExitCode, ServiceState, ServiceStatus,
        ServiceType,
    };
    use windows_service::service_control_handler::{self, ServiceControlHandlerResult};

    let stop_notify = watch::channel(false).0;
    let stop_notify_clone = stop_notify.clone();

    let event_handler = move |control_event| -> ServiceControlHandlerResult {
        match control_event {
            ServiceControl::Stop | ServiceControl::Shutdown => {
                info!("Windows Service stop/shutdown event received");
                stop_notify_clone.send_replace(true);
                ServiceControlHandlerResult::NoError
            }
            ServiceControl::Interrogate => ServiceControlHandlerResult::NoError,
            _ => ServiceControlHandlerResult::NotImplemented,
        }
    };

    let status_handle = match service_control_handler::register(SERVICE_NAME, event_handler) {
        Ok(h) => h,
        Err(e) => {
            error!("Failed to register service control handler: {}", e);
            return;
        }
    };

    if let Err(e) = status_handle.set_service_status(ServiceStatus {
        service_type: ServiceType::OWN_PROCESS,
        current_state: ServiceState::StartPending,
        controls_accepted: ServiceControlAccept::empty(),
        exit_code: ServiceExitCode::Win32(0),
        checkpoint: 1,
        wait_hint: Duration::from_secs(30),
        process_id: None,
    }) {
        error!("Cannot report START_PENDING: {e}");
        return;
    }

    let rt = match tokio::runtime::Builder::new_multi_thread()
        .enable_all()
        .build()
    {
        Ok(r) => r,
        Err(e) => {
            error!("Failed to create Tokio multi-threaded runtime: {}", e);
            let _ = status_handle.set_service_status(ServiceStatus {
                service_type: ServiceType::OWN_PROCESS,
                current_state: ServiceState::Stopped,
                controls_accepted: ServiceControlAccept::empty(),
                exit_code: ServiceExitCode::Win32(1),
                checkpoint: 0,
                wait_hint: Duration::default(),
                process_id: None,
            });
            return;
        }
    };

    let svc_res = rt.block_on(async_main(stop_notify, false, || {
        status_handle.set_service_status(ServiceStatus {
            service_type: ServiceType::OWN_PROCESS,
            current_state: ServiceState::Running,
            controls_accepted: ServiceControlAccept::STOP | ServiceControlAccept::SHUTDOWN,
            exit_code: ServiceExitCode::Win32(0),
            checkpoint: 0,
            wait_hint: Duration::default(),
            process_id: None,
        })?;
        Ok(())
    }));
    if let Err(e) = &svc_res {
        error!("Service failed: {e:#}");
    }
    let exit_code = if svc_res.is_ok() {
        ServiceExitCode::Win32(0)
    } else {
        ServiceExitCode::Win32(1)
    };

    let _ = status_handle.set_service_status(ServiceStatus {
        service_type: ServiceType::OWN_PROCESS,
        current_state: ServiceState::Stopped,
        controls_accepted: ServiceControlAccept::empty(),
        exit_code,
        checkpoint: 0,
        wait_hint: Duration::default(),
        process_id: None,
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    fn test_params() -> ConnectTunnelParams {
        serde_json::from_value(json!({
            "profile_name": "latest", "core_kind": "sing-box", "config_content": "{}",
            "config_filename": "config.json", "core_args": [], "server_host": "example.org",
            "server_ips": [], "dns_servers": [], "kill_switch": false, "tun_enabled": false
        }))
        .unwrap()
    }

    #[tokio::test]
    async fn cancellation_is_sticky_and_session_scoped() {
        let mut state = ServiceState::default();
        let (first, mut dns) = state.begin_session().unwrap();
        let mut watchdog = dns.clone();
        assert!(state.is_current(first));
        state.cancel_session();
        let (next, mut new_dns) = state.begin_session().unwrap();
        assert!(next > first);
        assert!(!state.is_current(first));
        assert!(state.is_current(next));
        assert!(dns.changed().await.is_err());
        assert!(watchdog.changed().await.is_err());
        assert!(!new_dns.has_changed().unwrap());
        state.cancel_session();
        assert!(new_dns.changed().await.is_err());
    }

    #[tokio::test]
    async fn pending_transition_does_not_block_status_or_allow_a_late_connect() {
        let ctx = ServiceContext::new(PathBuf::new());
        let guard = ctx.transition.lock().await;
        let mut state = ctx.state.lock().await;
        state.auto_connect_on_boot = true;
        state.last_connect_params = Some(test_params());
        assert!(state.boot_params().is_some());
        state.begin_session().unwrap();
        assert!(state.boot_params().is_none());
        // Keep this test isolated even on regressions in auto_connect.
        state.last_connect_params = None;
        state.cancel_session();
        drop(state);
        let boot = ctx.auto_connect();
        tokio::pin!(boot);
        assert!(tokio::time::timeout(Duration::from_millis(10), &mut boot)
            .await
            .is_err());
        let status = ctx
            .handle_ipc(IpcRequest {
                id: 1,
                method: "GetStatus".into(),
                params: None,
            })
            .await;
        assert!(status.error.is_none());
        drop(guard);
        boot.await.unwrap();
        assert_eq!(ctx.state.lock().await.session_id, 1);
    }

    #[tokio::test]
    async fn atomic_config_preserves_latest_params_and_previous_file_on_failure() {
        let dir = std::env::temp_dir().join(format!("buster-config-{}", std::process::id()));
        tokio::fs::create_dir_all(&dir).await.unwrap();
        let ctx = ServiceContext::new(dir.clone());
        ctx.save_config(&ServiceConfig::default()).await.unwrap();
        let params = test_params();
        ctx.state.lock().await.last_connect_params = Some(params);
        ctx.set_auto_connect(true).await.unwrap();
        let saved = ctx.load_config().await;
        assert!(saved.auto_connect_on_boot);
        assert_eq!(saved.last_connect_params.unwrap().profile_name, "latest");
        let temp = ctx.config_file().with_extension("json.tmp");
        assert!(!temp.exists());
        tokio::fs::create_dir(&temp).await.unwrap();
        assert!(ctx.set_auto_connect(false).await.is_err());
        assert!(ctx.load_config().await.auto_connect_on_boot);
        assert!(ctx.state.lock().await.auto_connect_on_boot);
        tokio::fs::remove_dir_all(dir).await.unwrap();
    }
}

#[cfg(test)]
mod pipe_tests;
