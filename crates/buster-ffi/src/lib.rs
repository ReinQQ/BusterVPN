//! Panic-safe C ABI bridge exposing BusterVPN core, storage, networking, diagnostics, and updater APIs.
#![cfg(windows)]

use std::collections::HashMap;
use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::panic::AssertUnwindSafe;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};
use std::time::Duration;

use chrono::Utc;
use serde_json::{json, Value};
use tokio::runtime::{Builder, Runtime};
use tokio::task::JoinSet;
use uuid::Uuid;

use buster_core::config::singbox_builder::{
    build_singbox_config, build_xray_vless_detour_config_from_parsed, SingboxBuildParams,
};
use buster_core::country::backfill_profile_country_code;
use buster_core::models::{
    validate_network_mode_change, AppSettings, RoutingMode, ServerProfile, SubscriptionRecord,
    XrayProtocol,
};
use buster_core::parsing::parse_share_link;
use buster_core::search::{
    apply_routing_preset, fuzzy_search_profiles, select_smart_connect_profile, RoutingPreset,
};
use buster_core::services::updater::{extract_update_zip, generate_transition_update_bat};
use buster_core::services::{IpInfoService, LatencyService, SubscriptionService, UpdaterService};
use buster_core::{assets::ADBLOCK_SRS, config::resolve_dns, models::DnsPreset};
use buster_windows::ipc::ConnectTunnelParams;
use buster_windows::proxy::SystemProxySettings;
use buster_windows::{
    allocate_proxy_pair, check_system_conflicts, resolve_server_ipv4, run_maintenance_action,
    sync_runtime_assets, ProfileStore, SettingsStore, SubscriptionStore, SystemProxyManager,
};

static RUNTIME: OnceLock<Result<Runtime, String>> = OnceLock::new();
use buster_core::services::{native_update, ClientUpdateStatus};

static LAST_CHECK: Mutex<Option<ClientUpdateStatus>> = Mutex::new(None);
static PREPARE_LOCK: Mutex<Option<[std::fs::File; 2]>> = Mutex::new(None);
static SETTINGS_LOCK: Mutex<()> = Mutex::new(());
static SUBSCRIPTIONS_LOCK: Mutex<()> = Mutex::new(());
static PROFILES_LOCK: Mutex<()> = Mutex::new(());

fn runtime() -> Result<&'static Runtime, String> {
    let entry = RUNTIME.get_or_init(|| {
        Builder::new_multi_thread()
            .worker_threads(2)
            .enable_all()
            .build()
            .map_err(|e| format!("failed to initialize tokio runtime: {}", e))
    });
    entry.as_ref().map_err(Clone::clone)
}

fn data_dir() -> PathBuf {
    if let Ok(override_dir) = std::env::var("BUSTERVPN_DATA_DIR") {
        let trimmed = override_dir.trim();
        if !trimmed.is_empty() {
            return PathBuf::from(trimmed);
        }
    }
    if let Ok(local) = std::env::var("LOCALAPPDATA") {
        PathBuf::from(local).join("BusterVPN")
    } else {
        PathBuf::from(".bustervpn")
    }
}

fn to_c_string(payload: Value) -> *mut c_char {
    let serialized = serde_json::to_string(&payload)
        .unwrap_or_else(|e| format!(r#"{{"ok":false,"error":"serialization failed: {}"}}"#, e));
    let sanitized = serialized.replace('\0', " ");
    match CString::new(sanitized) {
        Ok(c) => c.into_raw(),
        Err(_) => std::ptr::null_mut(),
    }
}

fn ffi_json_call<F>(f: F) -> *mut c_char
where
    F: FnOnce() -> Result<Value, String>,
{
    ffi_payload(|| f().map(|data| json!({ "ok": true, "data": data })))
}

fn ffi_payload(f: impl FnOnce() -> Result<Value, String>) -> *mut c_char {
    std::panic::catch_unwind(AssertUnwindSafe(|| {
        let payload = match f() {
            Ok(data) => data,
            Err(err) => json!({ "ok": false, "error": err }),
        };
        to_c_string(payload)
    }))
    .unwrap_or_else(|_| {
        c"{\"ok\":false,\"error\":\"panic inside buster_ffi\"}"
            .to_owned()
            .into_raw()
    })
}

fn ffi_int_call<F>(f: F) -> i32
where
    F: FnOnce() -> Result<(), i32>,
{
    match std::panic::catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(())) => 0,
        Ok(Err(code)) => code,
        Err(_) => -99,
    }
}

fn read_c_str(ptr: *const c_char, param_name: &str) -> Result<String, String> {
    if ptr.is_null() {
        return Err(format!("null pointer passed for '{}'", param_name));
    }
    // SAFETY: Caller guarantees `ptr` is non-null and points to a valid NUL-terminated C string
    // for the duration of this FFI call.
    let cstr = unsafe { CStr::from_ptr(ptr) };
    cstr.to_str()
        .map(|s| s.to_string())
        .map_err(|e| format!("invalid UTF-8 in '{}': {}", param_name, e))
}

/// Frees a UTF-8 string previously returned by `buster_*_json` exports.
///
/// # Safety
/// `ptr` must be either null or a pointer previously returned by this library via
/// `CString::into_raw`, and must not be freed more than once.
#[no_mangle]
pub unsafe extern "C" fn buster_free_string(ptr: *mut c_char) {
    if ptr.is_null() {
        return;
    }
    let _ = std::panic::catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: Caller guarantees `ptr` was allocated by `CString::into_raw` in this DLL
        // and has not been freed before.
        unsafe {
            drop(CString::from_raw(ptr));
        }
    }));
}

#[no_mangle]
pub extern "C" fn buster_load_profiles_json() -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let _guard = PROFILES_LOCK
            .lock()
            .map_err(|_| "profiles lock poisoned".to_string())?;
        let store = ProfileStore::new(data_dir().join("profiles.dat"));
        let mut profiles = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;
        for profile in &mut profiles {
            backfill_profile_country_code(profile);
        }
        serde_json::to_value(profiles).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_save_profiles_json(profiles_json: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let raw = read_c_str(profiles_json, "profiles_json")?;
        let profiles: Vec<ServerProfile> =
            serde_json::from_str(&raw).map_err(|e| format!("invalid profiles JSON: {}", e))?;
        for profile in &profiles {
            profile
                .validate()
                .map_err(|e| format!("invalid profile '{}': {}", profile.name, e))?;
        }

        let rt = runtime()?;
        let _guard = PROFILES_LOCK
            .lock()
            .map_err(|_| "profiles lock poisoned".to_string())?;
        let store = ProfileStore::new(data_dir().join("profiles.dat"));
        rt.block_on(store.save(&profiles))
            .map_err(|e| format!("{:#}", e))?;
        Ok(json!({ "saved": profiles.len() }))
    })
}

#[no_mangle]
pub extern "C" fn buster_load_settings_json() -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let _guard = SETTINGS_LOCK
            .lock()
            .map_err(|_| "settings lock poisoned".to_string())?;
        let store = SettingsStore::new(data_dir().join("settings.json"));
        let mut settings = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;
        let autostart = rt
            .block_on(rt.spawn_blocking(buster_windows::autostart::is_autostart_enabled))
            .unwrap_or(false);
        if autostart {
            settings.start_with_windows = true;
        }
        serde_json::to_value(settings).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_save_settings_json(
    settings_json: *const c_char,
    tunnel_busy: bool,
) -> *mut c_char {
    ffi_json_call(|| {
        let raw = read_c_str(settings_json, "settings_json")?;
        let next: AppSettings =
            serde_json::from_str(&raw).map_err(|e| format!("invalid settings JSON: {}", e))?;

        let rt = runtime()?;
        let _guard = SETTINGS_LOCK
            .lock()
            .map_err(|_| "settings lock poisoned".to_string())?;
        let store = SettingsStore::new(data_dir().join("settings.json"));
        let current = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;

        validate_network_mode_change(&current, &next, tunnel_busy)?;
        resolve_dns(next.dns_preset, &next.custom_dns_servers)?;

        rt.block_on(store.save(&next))
            .map_err(|e| format!("{:#}", e))?;
        Ok(json!({ "saved": true }))
    })
}

#[no_mangle]
pub extern "C" fn buster_parse_share_link_json(link: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let raw_link = read_c_str(link, "link")?;
        let parsed = parse_share_link(&raw_link).map_err(|e| e.to_string())?;
        let profile = parsed.to_profile(Some(raw_link));
        serde_json::to_value(profile).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_build_connect_params_json(
    profile_id: *const c_char,
    tun_enabled: bool,
    sys_proxy: bool,
    kill_switch: bool,
) -> *mut c_char {
    ffi_json_call(|| {
        let requested_id = read_c_str(profile_id, "profile_id")?;
        let rt = runtime()?;
        let root_dir = data_dir();
        let profile_store = ProfileStore::new(root_dir.join("profiles.dat"));
        let settings_store = SettingsStore::new(root_dir.join("settings.json"));

        let profiles = {
            let _guard = PROFILES_LOCK
                .lock()
                .map_err(|_| "profiles lock poisoned".to_string())?;
            rt.block_on(profile_store.load())
                .map_err(|e| format!("{:#}", e))?
        };
        if profiles.is_empty() {
            return Err("No server profiles available".to_string());
        }

        let settings = {
            let _guard = SETTINGS_LOCK
                .lock()
                .map_err(|_| "settings lock poisoned".to_string())?;
            rt.block_on(settings_store.load())
                .map_err(|e| format!("{:#}", e))?
        };

        let dns = resolve_dns(settings.dns_preset, &settings.custom_dns_servers)?;
        let trimmed = requested_id.trim();
        let profile = if trimmed.is_empty() {
            if let Some(fav) = profiles.iter().find(|p| p.is_favorite) {
                fav.clone()
            } else if let Some(last_id) = settings.last_profile_id {
                profiles
                    .iter()
                    .find(|p| p.id == last_id)
                    .cloned()
                    .unwrap_or_else(|| profiles[0].clone())
            } else {
                profiles[0].clone()
            }
        } else if let Ok(uuid) = Uuid::parse_str(trimmed) {
            profiles
                .iter()
                .find(|p| p.id == uuid)
                .cloned()
                .ok_or_else(|| format!("Server profile '{}' not found", trimmed))?
        } else {
            profiles
                .iter()
                .find(|p| p.name.eq_ignore_ascii_case(trimmed))
                .cloned()
                .ok_or_else(|| format!("Server profile '{}' not found", trimmed))?
        };

        let raw_link = profile
            .raw_link
            .as_deref()
            .ok_or_else(|| format!("Profile '{}' has no raw share link payload", profile.name))?;
        let parsed_server =
            parse_share_link(raw_link).map_err(|e| format!("Failed to parse share link: {}", e))?;

        let server_host = profile
            .host
            .as_deref()
            .or(parsed_server.host.as_deref())
            .unwrap_or("127.0.0.1")
            .to_string();

        let runtime_dir = root_dir.join("runtime");
        let search_dirs = [root_dir.join("cores")];
        let runtime_dir_bg = runtime_dir.clone();
        let host_bg = server_host.clone();
        let (ports, server_ips) = rt
            .block_on(rt.spawn_blocking(move || {
                let ports = allocate_proxy_pair()
                    .map_err(|e| format!("Failed to allocate local proxy ports: {}", e))?;
                let server_ips = resolve_server_ipv4(&host_bg).map_err(|e| {
                    format!("Failed to resolve server hostname '{}': {}", host_bg, e)
                })?;
                sync_runtime_assets(&runtime_dir_bg, &search_dirs)
                    .map_err(|e| format!("Failed to synchronize runtime assets: {}", e))?;
                Ok::<_, String>((ports, server_ips))
            }))
            .map_err(|e| format!("Blocking setup task panicked: {}", e))??;

        let routing_mode = RoutingMode::from_switches(tun_enabled, sys_proxy);
        let is_vless = parsed_server
            .xray
            .as_ref()
            .is_some_and(|x| x.protocol == XrayProtocol::Vless);

        let mut sb_params = SingboxBuildParams::new(&parsed_server, routing_mode);
        sb_params.socks_port = ports.socks_port;
        sb_params.http_port = ports.http_port;
        sb_params.bypass_local_networks = settings.bypass_local_networks;
        sb_params.bypass_ru = settings.bypass_ru;
        sb_params.block_quic = settings.block_quic;
        sb_params.routing_rules = &settings.routing_rules;
        sb_params.working_dir = Some(&runtime_dir);
        sb_params.split_tunneling = Some(settings.split_tunneling.clone());
        sb_params.dns_preset = settings.dns_preset;
        sb_params.dns_servers = Some(settings.custom_dns_servers);
        sb_params.adblock_enabled = settings.adblock_enabled;
        sb_params.resolved_server_ips = Some(server_ips.clone());

        let mut sidecar_config: Option<String> = None;
        let mut sidecar_filename: Option<String> = None;
        let mut sidecar_args: Option<Vec<String>> = None;

        if is_vless {
            if !runtime_dir.join("xray.exe").is_file() {
                return Err(
                    "xray.exe missing in runtime directory (VLESS zero-fallback rule)".to_string(),
                );
            }
            let detour_port = std::net::TcpListener::bind("127.0.0.1:0")
                .and_then(|l| l.local_addr().map(|a| a.port()))
                .map_err(|e| {
                    format!("Failed to allocate local port for xray.exe sidecar: {}", e)
                })?;
            let xray_cfg = build_xray_vless_detour_config_from_parsed(&parsed_server, detour_port)
                .map_err(|e| format!("Failed to build Xray VLESS detour config: {}", e))?;
            sb_params.vless_socks_detour_port = Some(detour_port);
            sidecar_config = Some(xray_cfg);
            sidecar_filename = Some("xray_detour_config.json".to_string());
            sidecar_args = Some(vec![
                "run".to_string(),
                "-c".to_string(),
                "xray_detour_config.json".to_string(),
            ]);
        }

        let config_json = build_singbox_config(&sb_params)
            .map_err(|e| format!("Failed to build Sing-box JSON configuration: {}", e))?;

        let config_file = runtime_dir.join("singbox_config.json");
        let abs_config_str = {
            let s = config_file.to_string_lossy().to_string();
            s.strip_prefix(r"\\?\").unwrap_or(&s).to_string()
        };

        let connect_params = ConnectTunnelParams {
            profile_name: profile.name.clone(),
            core_kind: "sing-box".to_string(),
            config_content: config_json,
            config_filename: "singbox_config.json".to_string(),
            core_args: vec!["run".to_string(), "-c".to_string(), abs_config_str],
            server_host,
            server_ips,
            dns_servers: dns.adapter,
            kill_switch,
            tun_enabled: routing_mode.has_tun(),
            cores_dir: Some(runtime_dir.to_string_lossy().to_string()),
            sidecar_config,
            sidecar_filename,
            sidecar_args,
            http_port: Some(ports.http_port),
        };

        Ok(json!({
            "adblock_ruleset_missing": settings.adblock_enabled && !runtime_dir.join(ADBLOCK_SRS).is_file(),
            "connect_params": connect_params,
            "http_port": ports.http_port,
            "socks_port": ports.socks_port,
            "profile_id": profile.id,
            "profile_name": profile.name,
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_wininet_proxy_enable(http_port: u16, socks_port: u16) -> i32 {
    ffi_int_call(|| {
        if http_port == 0 && socks_port == 0 {
            return Err(-2);
        }
        let manager = SystemProxyManager::new(data_dir().join("proxy_journal.json"));
        let settings = SystemProxySettings {
            http_port: (http_port > 0).then_some(http_port),
            socks_port: (socks_port > 0).then_some(socks_port),
            bypass_entries: vec![],
        };
        manager.enable(&settings).map_err(|_| -1)
    })
}

#[no_mangle]
pub extern "C" fn buster_wininet_proxy_disable() -> i32 {
    ffi_int_call(|| {
        let manager = SystemProxyManager::new(data_dir().join("proxy_journal.json"));
        manager.disable().map_err(|_| -1)
    })
}

#[no_mangle]
pub extern "C" fn buster_check_update_json() -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let updater = UpdaterService::new();
        let status = rt
            .block_on(updater.check_client_update())
            .map_err(|e| format!("{:#}", e))?;
        *LAST_CHECK.lock().map_err(|e| e.to_string())? = Some(status.clone());
        serde_json::to_value(status).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_prepare_native_update_json(snapshot: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        // SAFETY: the C caller keeps this NUL-terminated input alive through the call.
        let raw = read_c_str(snapshot, "snapshot")?;
        let pin: ClientUpdateStatus = serde_json::from_str(&raw).map_err(|e| e.to_string())?;
        let mut guard = PREPARE_LOCK.try_lock().map_err(|e| e.to_string())?;
        *guard = None;
        let prepared = runtime()?
            .block_on(native_update::prepare(&pin))
            .map_err(|e| format!("{e:#}"))?;
        *guard = Some(prepared.locks);
        Ok(prepared.response)
    })
}

#[no_mangle]
pub extern "C" fn buster_download_update_json(target_dir: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let dir_str = read_c_str(target_dir, "target_dir")?;
        if dir_str.trim().is_empty() {
            return Err("target_dir cannot be empty".to_string());
        }
        let rt = runtime()?;
        let updater = UpdaterService::new();
        let _guard = PREPARE_LOCK.try_lock().map_err(|e| e.to_string())?;
        let pin = LAST_CHECK
            .lock()
            .map_err(|e| e.to_string())?
            .clone()
            .ok_or("Check for updates first")?;
        let downloaded = rt
            .block_on(updater.download_client_update_to_dir(Path::new(dir_str.trim()), &pin))
            .map_err(|e| format!("{:#}", e))?;
        serde_json::to_value(downloaded).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_verify_cores_json(cores_dir: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let dir_str = read_c_str(cores_dir, "cores_dir")?;
        if dir_str.trim().is_empty() {
            return Err("cores_dir cannot be empty".to_string());
        }
        let rt = runtime()?;
        let updater = UpdaterService::new();
        let root_dir = data_dir();
        let runtime_dir = root_dir.join("runtime");
        let search_dirs = [root_dir.join("cores")];
        let runtime_dir_sync = runtime_dir.clone();
        // Only fill missing runtime assets without clobbering already-updated runtime files.
        rt.block_on(rt.spawn_blocking(move || {
            let missing_any = buster_core::services::updater::CORE_COMPONENTS
                .iter()
                .any(|name| !runtime_dir_sync.join(name).is_file());
            if missing_any {
                sync_runtime_assets(&runtime_dir_sync, &search_dirs)?;
            }
            Ok::<_, buster_windows::WindowsError>(())
        }))
        .map_err(|e| format!("Runtime sync task failed: {e}"))?
        .map_err(|e| e.to_string())?;
        let report = rt
            .block_on(updater.check_cores(Path::new(dir_str.trim()), Some(&runtime_dir)))
            .map_err(|e| format!("{e:#}"))?;
        serde_json::to_value(report).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_update_cores_json(cores_dir: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let dir_str = read_c_str(cores_dir, "cores_dir")?;
        if dir_str.trim().is_empty() {
            return Err("cores_dir cannot be empty".to_string());
        }
        let rt = runtime()?;
        let updater = UpdaterService::new();
        let runtime_dir = data_dir().join("runtime");
        let report = rt
            .block_on(updater.update_cores(Path::new(dir_str.trim()), Some(&runtime_dir)))
            .map_err(|e| format!("{:#}", e))?;
        serde_json::to_value(report).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_fetch_ip_info_json(http_port: u16) -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let service = IpInfoService::new();
        let use_proxy = http_port > 0;
        let port_opt = use_proxy.then_some(http_port);
        let info = rt
            .block_on(service.fetch_ip_info_on_port(use_proxy, port_opt))
            .map_err(|e| format!("{:#}", e))?;
        serde_json::to_value(info).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_fuzzy_search_profiles(query: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let q = read_c_str(query, "query")?;
        let rt = runtime()?;
        let mut profiles = {
            let _guard = PROFILES_LOCK
                .lock()
                .map_err(|_| "profiles lock poisoned".to_string())?;
            let store = ProfileStore::new(data_dir().join("profiles.dat"));
            rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?
        };
        for profile in &mut profiles {
            backfill_profile_country_code(profile);
        }
        let result = fuzzy_search_profiles(&profiles, &q);
        serde_json::to_value(result).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_ping_all_profiles_json() -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let store = ProfileStore::new(data_dir().join("profiles.dat"));
        let mut profiles = {
            let _guard = PROFILES_LOCK
                .lock()
                .map_err(|_| "profiles lock poisoned".to_string())?;
            rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?
        };

        let results: HashMap<Uuid, Option<u64>> = rt.block_on(async {
            let mut join_set = JoinSet::new();
            let semaphore = std::sync::Arc::new(tokio::sync::Semaphore::new(16));
            for profile in &profiles {
                let id = profile.id;
                let host = profile.host.clone().unwrap_or_default();
                let port = profile.port;
                let sem = semaphore.clone();
                join_set.spawn(async move {
                    let _permit = sem.acquire().await.ok();
                    let svc = LatencyService::new(Duration::from_millis(1500));
                    let res = svc.ping_tcp(&host, port).await.ok();
                    (id, res)
                });
            }
            let mut map = HashMap::new();
            while let Some(joined) = join_set.join_next().await {
                if let Ok((id, latency_opt)) = joined {
                    map.insert(id, latency_opt);
                }
            }
            map
        });

        let now = Utc::now();
        let mut string_map = HashMap::new();
        {
            let _guard = PROFILES_LOCK
                .lock()
                .map_err(|_| "profiles lock poisoned".to_string())?;
            let mut latest_profiles = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;
            for profile in &mut latest_profiles {
                if let Some(latency_opt) = results.get(&profile.id) {
                    match latency_opt {
                        Some(ms) => {
                            profile.last_latency_ms = Some(*ms as i64);
                            profile.last_latency_at_utc = Some(now);
                            string_map.insert(profile.id.to_string(), *ms as i64);
                        }
                        None => {
                            profile.last_latency_ms = Some(-1);
                            string_map.insert(profile.id.to_string(), -1);
                        }
                    }
                }
            }
            rt.block_on(store.save(&latest_profiles))
                .map_err(|e| format!("{:#}", e))?;
            profiles = latest_profiles;
        }

        Ok(json!({
            "latencies": string_map,
            "profiles": profiles,
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_smart_connect_profile_json() -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let profiles = {
            let _guard = PROFILES_LOCK
                .lock()
                .map_err(|_| "profiles lock poisoned".to_string())?;
            let store = ProfileStore::new(data_dir().join("profiles.dat"));
            rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?
        };
        let selected = select_smart_connect_profile(&profiles)
            .cloned()
            .ok_or_else(|| "No server profiles available for Smart Connect".to_string())?;
        serde_json::to_value(selected).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_apply_routing_preset_json(preset_id: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let raw_id = read_c_str(preset_id, "preset_id")?;
        let preset = RoutingPreset::parse(&raw_id)
            .ok_or_else(|| format!("Unknown routing preset '{}'", raw_id))?;

        let rt = runtime()?;
        let _guard = SETTINGS_LOCK
            .lock()
            .map_err(|_| "settings lock poisoned".to_string())?;
        let store = SettingsStore::new(data_dir().join("settings.json"));
        let mut settings = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;

        apply_routing_preset(&mut settings, preset);
        rt.block_on(store.save(&settings))
            .map_err(|e| format!("{:#}", e))?;

        Ok(json!({
            "saved": true,
            "preset": raw_id.trim(),
            "settings": settings,
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_fetch_diagnostics_json(http_port: u16) -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let service = IpInfoService::new();
        let is_connected = http_port > 0;
        let port_opt = is_connected.then_some(http_port);
        let report = rt.block_on(service.fetch_diagnostics(is_connected, port_opt));
        serde_json::to_value(report).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_check_conflicts_json(tunnel_active: bool) -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let report = rt
            .block_on(rt.spawn_blocking(move || check_system_conflicts(tunnel_active)))
            .map_err(|e| format!("Conflict check task panicked: {}", e))?
            .map_err(|e| format!("{e:#}"))?;
        serde_json::to_value(report).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_maintenance_action_json(action: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let action_str = read_c_str(action, "action")?;
        let rt = runtime()?;
        let app_dir = data_dir();
        if action_str.trim().eq_ignore_ascii_case("update_cores") {
            let updater = UpdaterService::new();
            let cores_dir = app_dir.join("cores");
            let runtime_dir = app_dir.join("runtime");
            let report = rt
                .block_on(updater.update_cores(&cores_dir, Some(&runtime_dir)))
                .map_err(|e| format!("{:#}", e))?;
            return Ok(json!({
                "message": report.message,
                "report": report,
            }));
        }
        let message = rt
            .block_on(rt.spawn_blocking(move || run_maintenance_action(&action_str, &app_dir)))
            .map_err(|e| format!("Maintenance task panicked: {}", e))?
            .map_err(|e| format!("{:#}", e))?;
        Ok(json!({ "message": message }))
    })
}

#[no_mangle]
pub extern "C" fn buster_extract_update_json(
    zip_path: *const c_char,
    staging_dir: *const c_char,
) -> *mut c_char {
    ffi_json_call(|| {
        let zip_str = read_c_str(zip_path, "zip_path")?;
        let staging_str = read_c_str(staging_dir, "staging_dir")?;
        if zip_str.trim().is_empty() || staging_str.trim().is_empty() {
            return Err("zip_path and staging_dir cannot be empty".to_string());
        }
        let effective =
            extract_update_zip(Path::new(zip_str.trim()), Path::new(staging_str.trim()))
                .map_err(|e| format!("{:#}", e))?;
        Ok(json!({
            "staging_dir": effective.to_string_lossy().to_string(),
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_prepare_transition_update_json(
    staging_dir: *const c_char,
    target_dir: *const c_char,
    parent_pid: u32,
    cleanup_webview2: bool,
) -> *mut c_char {
    ffi_json_call(|| {
        let staging_str = read_c_str(staging_dir, "staging_dir")?;
        let target_str = read_c_str(target_dir, "target_dir")?;
        if staging_str.trim().is_empty() || target_str.trim().is_empty() {
            return Err("staging_dir and target_dir cannot be empty".to_string());
        }

        let staging_path = PathBuf::from(staging_str.trim());
        let target_path = PathBuf::from(target_str.trim());
        let launch_exe = target_path.join("BusterVPN.exe");
        let pid = if parent_pid == 0 {
            std::process::id()
        } else {
            parent_pid
        };

        let script = generate_transition_update_bat(
            pid,
            &staging_path,
            &target_path,
            &launch_exe,
            cleanup_webview2,
        );

        let bat_dir = staging_path
            .parent()
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or_else(|| Path::new("."));
        std::fs::create_dir_all(bat_dir)
            .map_err(|e| format!("Failed to create directory for update.bat: {}", e))?;
        let bat_path = bat_dir.join("update.bat");
        std::fs::write(&bat_path, &script)
            .map_err(|e| format!("Failed to write update.bat: {}", e))?;

        Ok(json!({
            "bat_path": bat_path.to_string_lossy().to_string(),
            "script": script,
        }))
    })
}

fn default_sub_title_from_url(url: &str) -> String {
    url.split("://")
        .nth(1)
        .and_then(|rest| rest.split(['/', '?', '#']).next())
        .and_then(|authority| authority.rsplit('@').next())
        .map(str::trim)
        .filter(|host| !host.is_empty())
        .unwrap_or("Подписка")
        .to_string()
}

fn parse_uuid_param(raw: *const c_char, param_name: &str) -> Result<Uuid, String> {
    let val = read_c_str(raw, param_name)?;
    let trimmed = val.trim();
    if trimmed.is_empty() {
        return Err(format!("'{}' cannot be empty", param_name));
    }
    Uuid::parse_str(trimmed).map_err(|e| format!("Invalid UUID in '{}': {}", param_name, e))
}

#[no_mangle]
pub extern "C" fn buster_import_share_link_json(link: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let raw_input = read_c_str(link, "link")?;
        let trimmed = raw_input.trim();
        if trimmed.is_empty() {
            return Err("Введите хотя бы одну VPN-ссылку для импорта".to_string());
        }

        let non_comment_lines: Vec<&str> = trimmed
            .lines()
            .map(str::trim)
            .filter(|l| !l.is_empty() && !l.starts_with('#'))
            .collect();

        let mut new_profiles: Vec<ServerProfile> = Vec::new();
        let mut warnings: Vec<String> = Vec::new();

        if non_comment_lines.len() == 1 && non_comment_lines[0].contains("://") {
            let line = non_comment_lines[0];
            let parsed = parse_share_link(line).map_err(|e| e.to_string())?;
            let profile = parsed.to_profile(Some(line.to_string()));
            profile
                .validate()
                .map_err(|e| format!("Некорректный профиль: {}", e))?;
            new_profiles.push(profile);
        } else {
            let svc = SubscriptionService::new();
            let parsed_list = svc.parse_text_content(trimmed, None);
            for p in parsed_list {
                if let Err(e) = p.validate() {
                    warnings.push(format!("{}: {}", p.name, e));
                } else {
                    new_profiles.push(p);
                }
            }
            if new_profiles.is_empty() {
                return Err(
                    "Не удалось распознать ни одной корректной VPN-ссылки (поддерживаются vless, hysteria2/hy2, tuic, wg, ss, trojan, shadowtls, anytls)"
                        .to_string(),
                );
            }
        }

        let rt = runtime()?;
        let _guard = PROFILES_LOCK
            .lock()
            .map_err(|_| "profiles lock poisoned".to_string())?;
        let store = ProfileStore::new(data_dir().join("profiles.dat"));
        let mut existing = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;

        let mut imported = Vec::with_capacity(new_profiles.len());
        for candidate in new_profiles {
            if let Some(raw) = candidate.raw_link.as_deref() {
                if let Some(dup) = existing
                    .iter()
                    .find(|p| p.subscription_id.is_none() && p.raw_link.as_deref() == Some(raw))
                {
                    imported.push(dup.clone());
                    continue;
                }
            }
            existing.push(candidate.clone());
            imported.push(candidate);
        }

        rt.block_on(store.save(&existing))
            .map_err(|e| format!("{:#}", e))?;

        Ok(json!({
            "imported": imported.len(),
            "total": existing.len(),
            "profile": imported.first(),
            "profiles": imported,
            "warnings": warnings,
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_delete_profile_json(profile_id: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let target_uuid = parse_uuid_param(profile_id, "profile_id")?;
        let rt = runtime()?;
        let _guard = PROFILES_LOCK
            .lock()
            .map_err(|_| "profiles lock poisoned".to_string())?;
        let store = ProfileStore::new(data_dir().join("profiles.dat"));
        let mut profiles = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;

        let before = profiles.len();
        profiles.retain(|p| p.id != target_uuid);
        if profiles.len() == before {
            return Err(format!("Профиль '{}' не найден", target_uuid));
        }

        rt.block_on(store.save(&profiles))
            .map_err(|e| format!("{:#}", e))?;

        Ok(json!({
            "deleted": true,
            "id": target_uuid,
            "remaining": profiles.len(),
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_toggle_favorite_profile_json(profile_id: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let target_uuid = parse_uuid_param(profile_id, "profile_id")?;
        let rt = runtime()?;
        let _guard = PROFILES_LOCK
            .lock()
            .map_err(|_| "profiles lock poisoned".to_string())?;
        let store = ProfileStore::new(data_dir().join("profiles.dat"));
        let mut profiles = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;

        let updated = {
            let entry = profiles
                .iter_mut()
                .find(|p| p.id == target_uuid)
                .ok_or_else(|| format!("Профиль '{}' не найден", target_uuid))?;
            entry.is_favorite = !entry.is_favorite;
            entry.clone()
        };

        rt.block_on(store.save(&profiles))
            .map_err(|e| format!("{:#}", e))?;

        serde_json::to_value(updated).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_load_subscriptions_json() -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let _guard = SUBSCRIPTIONS_LOCK
            .lock()
            .map_err(|_| "subscriptions lock poisoned".to_string())?;
        let store = SubscriptionStore::new(data_dir().join("subscriptions.dat"));
        let subs = rt.block_on(store.load()).map_err(|e| format!("{:#}", e))?;
        Ok(Value::Array(
            subs.iter().map(subscription_summary).collect(),
        ))
    })
}

#[no_mangle]
pub extern "C" fn buster_add_subscription_json(
    url: *const c_char,
    name: *const c_char,
) -> *mut c_char {
    ffi_json_call(|| {
        let raw_url = read_c_str(url, "url")?;
        let trimmed_url = raw_url.trim().to_string();
        if !trimmed_url.starts_with("http://") && !trimmed_url.starts_with("https://") {
            return Err("URL подписки должен начинаться с http:// или https://".to_string());
        }

        let explicit_name = if name.is_null() {
            String::new()
        } else {
            read_c_str(name, "name")?.trim().to_string()
        };

        let rt = runtime()?;
        let sub_svc = SubscriptionService::new();
        let doc = rt
            .block_on(sub_svc.fetch(&trimmed_url))
            .map_err(|e| format!("Ошибка загрузки подписки: {:#}", e))?;

        if doc.profiles.is_empty() {
            let reason = doc
                .warnings
                .first()
                .cloned()
                .unwrap_or_else(|| "Подписка не содержит поддерживаемых серверов".to_string());
            return Err(reason);
        }

        let resolved_title = if !explicit_name.is_empty() {
            explicit_name
        } else if let Some(t) = doc.title.clone().filter(|s| !s.trim().is_empty()) {
            t
        } else {
            default_sub_title_from_url(&trimmed_url)
        };

        let mut record = SubscriptionRecord::new(trimmed_url, resolved_title);
        record.user_info = doc.user_info;
        record.profile_update_interval_hours = doc.profile_update_interval_hours;

        let mut new_profiles: Vec<ServerProfile> = doc
            .profiles
            .into_iter()
            .filter(|p| p.validate().is_ok())
            .collect();
        for p in &mut new_profiles {
            p.subscription_id = Some(record.id);
            p.group = record.title.clone();
        }
        record.node_count = new_profiles.len();
        record.updated_at_utc = Utc::now();

        let _sub_guard = SUBSCRIPTIONS_LOCK
            .lock()
            .map_err(|_| "subscriptions lock poisoned".to_string())?;
        let _prof_guard = PROFILES_LOCK
            .lock()
            .map_err(|_| "profiles lock poisoned".to_string())?;

        let root_dir = data_dir();
        let sub_store = SubscriptionStore::new(root_dir.join("subscriptions.dat"));
        let prof_store = ProfileStore::new(root_dir.join("profiles.dat"));

        let mut subs = rt
            .block_on(sub_store.load())
            .map_err(|e| format!("{:#}", e))?;
        let mut profiles = rt
            .block_on(prof_store.load())
            .map_err(|e| format!("{:#}", e))?;

        subs.push(record.clone());
        let imported = record.node_count;
        profiles.extend(new_profiles);

        rt.block_on(buster_windows::save_profiles_and_subscriptions(
            &root_dir, &profiles, &subs,
        ))
        .map_err(|e| format!("{:#}", e))?;

        Ok(json!({
            "subscription": subscription_summary(&record),
            "imported": imported,
            "warnings": doc.warnings,
        }))
    })
}

// Keep derived counters out of the DPAPI payload. Expiry is evaluated at read time.
fn subscription_summary(record: &SubscriptionRecord) -> Value {
    let mut value = json!(record);
    let info = record.user_info.as_ref();
    value["upload_bytes"] = json!(info.map(|i| i.uploaded_bytes));
    value["download_bytes"] = json!(info.map(|i| i.downloaded_bytes));
    value["total_bytes"] = json!(info.map(|i| i.total_bytes));
    value["expire_unix"] = json!(info.and_then(|i| i.expire_unix()));
    value["remaining_bytes"] = json!(info.map(|i| i.remaining_bytes()));
    value["is_expired"] = json!(info.is_some_and(|i| i.is_expired(Utc::now())));
    value
}

fn subscription_snapshot(rt: &Runtime, root: &Path) -> Result<Vec<SubscriptionRecord>, String> {
    let _guard = SUBSCRIPTIONS_LOCK.lock().map_err(|e| e.to_string())?;
    rt.block_on(SubscriptionStore::new(root.join("subscriptions.dat")).load())
        .map_err(|e| format!("{e:#}"))
}

fn refresh_subscription(
    rt: &Runtime,
    root: &Path,
    service: &SubscriptionService,
    original: &SubscriptionRecord,
) -> Result<Value, String> {
    let fetched = rt
        .block_on(service.fetch(&original.url))
        .map_err(|e| format!("Ошибка обновления подписки: {e:#}"))
        .and_then(|mut doc| {
            doc.profiles.retain(|p| p.validate().is_ok());
            if doc.profiles.is_empty() {
                return Err("Подписка не содержит поддерживаемых серверов".into());
            }
            Ok(doc)
        });
    // The network request can outlive a deletion or a newer manual refresh.
    let _sub_guard = SUBSCRIPTIONS_LOCK.lock().map_err(|e| e.to_string())?;
    let sub_store = SubscriptionStore::new(root.join("subscriptions.dat"));
    let mut subs = rt
        .block_on(sub_store.load())
        .map_err(|e| format!("{e:#}"))?;
    let rec = subs
        .iter_mut()
        .find(|r| r.id == original.id)
        .ok_or("Подписка была удалена")?;
    if rec.url != original.url || rec.updated_at_utc != original.updated_at_utc {
        return Err("Подписка изменилась во время загрузки".into());
    }
    let mut doc = match fetched {
        Ok(doc) => doc,
        Err(message) => {
            rec.last_error = Some(message.clone());
            rec.updated_at_utc = Utc::now();
            rt.block_on(sub_store.save(&subs))
                .map_err(|e| format!("{message}: {e:#}"))?;
            return Err(message);
        }
    };
    let _prof_guard = PROFILES_LOCK.lock().map_err(|e| e.to_string())?;
    let store = ProfileStore::new(root.join("profiles.dat"));
    let mut profiles = rt.block_on(store.load()).map_err(|e| format!("{e:#}"))?;
    let mut previous: HashMap<_, _> = profiles
        .iter()
        .filter(|p| p.subscription_id == Some(rec.id))
        .filter_map(|p| p.raw_link.as_deref().map(|link| (link, p)))
        .collect();
    for p in &mut doc.profiles {
        p.subscription_id = Some(rec.id);
        p.group = rec.title.clone();
        if let Some(old) = p.raw_link.as_deref().and_then(|link| previous.remove(link)) {
            p.id = old.id;
            p.is_favorite = old.is_favorite;
            p.last_latency_ms = old.last_latency_ms;
            p.last_latency_at_utc = old.last_latency_at_utc;
            p.created_at_utc = old.created_at_utc;
        }
    }
    profiles.retain(|p| p.subscription_id != Some(rec.id));
    rec.node_count = doc.profiles.len();
    profiles.extend(doc.profiles);
    rec.user_info = doc.user_info;
    rec.profile_update_interval_hours = doc.profile_update_interval_hours;
    rec.updated_at_utc = Utc::now();
    rec.last_error = None;
    let response = json!({"subscription":subscription_summary(rec),"imported":rec.node_count,"warnings":doc.warnings});
    rt.block_on(buster_windows::save_profiles_and_subscriptions(
        root, &profiles, &subs,
    ))
    .map_err(|e| format!("{e:#}"))?;
    Ok(response)
}

#[no_mangle]
pub extern "C" fn buster_update_subscription_json(sub_id: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let target = parse_uuid_param(sub_id, "sub_id")?;
        let rt = runtime()?;
        let root = data_dir();
        let record = subscription_snapshot(rt, &root)?
            .into_iter()
            .find(|r| r.id == target)
            .ok_or_else(|| format!("Подписка '{target}' не найдена"))?;
        refresh_subscription(rt, &root, &SubscriptionService::new(), &record)
    })
}

#[no_mangle]
pub extern "C" fn buster_delete_subscription_json(sub_id: *const c_char) -> *mut c_char {
    ffi_json_call(|| {
        let target_uuid = parse_uuid_param(sub_id, "sub_id")?;
        let rt = runtime()?;
        let _sub_guard = SUBSCRIPTIONS_LOCK
            .lock()
            .map_err(|_| "subscriptions lock poisoned".to_string())?;
        let _prof_guard = PROFILES_LOCK
            .lock()
            .map_err(|_| "profiles lock poisoned".to_string())?;

        let root_dir = data_dir();
        let sub_store = SubscriptionStore::new(root_dir.join("subscriptions.dat"));
        let prof_store = ProfileStore::new(root_dir.join("profiles.dat"));

        let mut subs = rt
            .block_on(sub_store.load())
            .map_err(|e| format!("{:#}", e))?;
        let before_subs = subs.len();
        subs.retain(|s| s.id != target_uuid);
        if subs.len() == before_subs {
            return Err(format!("Подписка '{}' не найдена", target_uuid));
        }

        let mut profiles = rt
            .block_on(prof_store.load())
            .map_err(|e| format!("{:#}", e))?;
        let before_profiles = profiles.len();
        profiles.retain(|p| p.subscription_id != Some(target_uuid));
        let removed_profiles = before_profiles.saturating_sub(profiles.len());

        rt.block_on(buster_windows::save_profiles_and_subscriptions(
            &root_dir, &profiles, &subs,
        ))
        .map_err(|e| format!("{:#}", e))?;

        Ok(json!({
            "deleted": true,
            "id": target_uuid,
            "removed_profiles": removed_profiles,
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_list_running_processes_json() -> *mut c_char {
    ffi_json_call(|| {
        let rt = runtime()?;
        let processes = rt
            .block_on(rt.spawn_blocking(buster_windows::running_processes::list_running_processes))
            .map_err(|e| format!("Process enumeration task panicked: {}", e))?
            .map_err(|e| format!("Failed to enumerate running processes: {}", e))?;

        let items: Vec<Value> = processes
            .into_iter()
            .map(|p| {
                let display = p
                    .name
                    .strip_suffix(".exe")
                    .or_else(|| p.name.strip_suffix(".EXE"))
                    .unwrap_or(&p.name)
                    .to_string();
                json!({
                    "name": display,
                    "exe_name": p.name,
                    "path": p.path,
                })
            })
            .collect();

        Ok(Value::Array(items))
    })
}

#[no_mangle]
pub extern "C" fn buster_take_storage_warnings_json() -> *mut c_char {
    ffi_payload(|| {
        serde_json::to_value(buster_windows::take_storage_warnings()).map_err(|e| e.to_string())
    })
}

#[no_mangle]
pub extern "C" fn buster_export_diagnostics_zip_json(
    output_path_or_null: *const c_char,
) -> *mut c_char {
    ffi_payload(|| {
        let output = if output_path_or_null.is_null() {
            None
        } else {
            Some(PathBuf::from(read_c_str(
                output_path_or_null,
                "output_path_or_null",
            )?))
        };
        let rt = runtime()?;
        let bundle = rt
            .block_on(rt.spawn_blocking(move || {
                buster_windows::export_diagnostics_zip(rt.handle(), &data_dir(), output.as_deref())
            }))
            .map_err(|e| format!("Diagnostics worker failed: {e}"))?
            .map_err(|e| format!("{e:#}"))?;
        Ok(json!({
            "ok": true, "path": bundle.path,
            "included": bundle.included, "missing": bundle.missing
        }))
    })
}

#[no_mangle]
pub extern "C" fn buster_refresh_due_subscriptions_json(force_all: bool) -> *mut c_char {
    ffi_payload(|| {
        let rt = runtime()?;
        let root = data_dir();
        let settings = {
            let _guard = SETTINGS_LOCK.lock().map_err(|e| e.to_string())?;
            rt.block_on(SettingsStore::new(root.join("settings.json")).load())
                .map_err(|e| format!("{e:#}"))?
        };
        let subscriptions = subscription_snapshot(rt, &root)?;
        let checked = subscriptions.len();
        let now = Utc::now();
        let mut updated = 0usize;
        let mut failed = Vec::new();
        let mut service = None;
        for sub in subscriptions
            .iter()
            .filter(|sub| sub.is_due(&settings, now, force_all))
        {
            match refresh_subscription(
                rt,
                &root,
                service.get_or_insert_with(SubscriptionService::new),
                sub,
            ) {
                Ok(_) => updated += 1,
                Err(error) => failed.push(json!({"id":sub.id,"name":sub.title,"error":error})),
            }
        }
        Ok(
            json!({"ok":true,"checked":checked,"updated":updated,"skipped":checked-updated-failed.len(),"failed":failed}),
        )
    })
}

#[no_mangle]
pub extern "C" fn buster_get_feature_capabilities_json() -> *mut c_char {
    ffi_payload(|| {
        let rt = runtime()?;
        let present = rt
            .block_on(rt.spawn_blocking(|| {
                let root = data_dir();
                buster_core::assets::cores_search_dirs()
                    .into_iter()
                    .chain([root.join("cores"), root.join("runtime")])
                    .any(|dir| dir.join(ADBLOCK_SRS).is_file())
            }))
            .map_err(|e| e.to_string())?;
        Ok(json!({"adblock_ruleset_present":present,"dns_presets":DnsPreset::ALL}))
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use buster_core::models::BackendKind;
    use buster_core::services::updater::{FALLBACK_MANIFEST_URL, PRIMARY_MANIFEST_URL};

    static ENV_LOCK: Mutex<()> = Mutex::new(());

    fn take_ffi_json(ptr: *mut c_char) -> Value {
        assert!(!ptr.is_null(), "FFI returned null pointer");
        // SAFETY: `ptr` was just returned by an FFI export in this module and is non-null.
        let s = unsafe { CStr::from_ptr(ptr) }
            .to_str()
            .expect("valid UTF-8")
            .to_string();
        // SAFETY: `ptr` was allocated by this crate's FFI layer and has not been freed.
        unsafe { buster_free_string(ptr) };
        serde_json::from_str(&s).expect("valid JSON envelope")
    }

    #[test]
    fn panics_are_converted_to_abi_errors() {
        let result = take_ffi_json(ffi_json_call(|| panic!("test JSON")));
        assert_eq!(
            result,
            json!({"ok": false, "error": "panic inside buster_ffi"})
        );
        assert_eq!(ffi_int_call(|| panic!("test integer")), -99);
    }

    #[test]
    fn test_null_pointers_and_free_null() {
        // SAFETY: Passing NULL to buster_free_string is explicitly safe and a no-op.
        unsafe { buster_free_string(std::ptr::null_mut()) };

        for resp in [
            take_ffi_json(buster_save_profiles_json(std::ptr::null())),
            take_ffi_json(buster_save_settings_json(std::ptr::null(), false)),
            take_ffi_json(buster_parse_share_link_json(std::ptr::null())),
            take_ffi_json(buster_build_connect_params_json(
                std::ptr::null(),
                false,
                true,
                false,
            )),
            take_ffi_json(buster_prepare_native_update_json(std::ptr::null())),
            take_ffi_json(buster_download_update_json(std::ptr::null())),
            take_ffi_json(buster_extract_update_json(
                std::ptr::null(),
                std::ptr::null(),
            )),
            take_ffi_json(buster_verify_cores_json(std::ptr::null())),
            take_ffi_json(buster_update_cores_json(std::ptr::null())),
            take_ffi_json(buster_fuzzy_search_profiles(std::ptr::null())),
            take_ffi_json(buster_apply_routing_preset_json(std::ptr::null())),
            take_ffi_json(buster_maintenance_action_json(std::ptr::null())),
            take_ffi_json(buster_prepare_transition_update_json(
                std::ptr::null(),
                std::ptr::null(),
                0,
                true,
            )),
            take_ffi_json(buster_import_share_link_json(std::ptr::null())),
            take_ffi_json(buster_delete_profile_json(std::ptr::null())),
            take_ffi_json(buster_toggle_favorite_profile_json(std::ptr::null())),
            take_ffi_json(buster_add_subscription_json(
                std::ptr::null(),
                std::ptr::null(),
            )),
            take_ffi_json(buster_update_subscription_json(std::ptr::null())),
            take_ffi_json(buster_delete_subscription_json(std::ptr::null())),
        ] {
            assert_eq!(resp["ok"], json!(false));
            assert!(resp["error"]
                .as_str()
                .unwrap_or_default()
                .contains("null pointer"));
        }

        assert_eq!(buster_wininet_proxy_enable(0, 0), -2);
    }

    #[test]
    fn test_invalid_utf8_rejected_gracefully() {
        let bad_bytes: [u8; 3] = [0xFF, 0xFE, 0x00];
        let resp = take_ffi_json(buster_parse_share_link_json(
            bad_bytes.as_ptr() as *const c_char
        ));
        assert_eq!(resp["ok"], json!(false));
        assert!(resp["error"].as_str().unwrap_or_default().contains("UTF-8"));
    }

    #[test]
    fn test_parse_share_link_json_roundtrip() {
        let link = CString::new(
            "vless://11111111-1111-4111-8111-111111111111@1.2.3.4:443?security=reality&pbk=testkey&sni=example.com#Node1",
        )
        .expect("cstring");
        let resp = take_ffi_json(buster_parse_share_link_json(link.as_ptr()));
        assert_eq!(resp["ok"], json!(true));
        assert_eq!(resp["data"]["name"], json!("Node1"));
        assert_eq!(resp["data"]["port"], json!(443));

        let bad = CString::new("not-a-link").expect("cstring");
        let err_resp = take_ffi_json(buster_parse_share_link_json(bad.as_ptr()));
        assert_eq!(err_resp["ok"], json!(false));
    }

    #[test]
    fn test_profiles_and_settings_dpapi_and_stage2_ffi() {
        let _guard = ENV_LOCK.lock().expect("env lock");
        let dir = std::env::temp_dir().join(format!("buster_ffi_test_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::env::set_var("BUSTERVPN_DATA_DIR", &dir);

        let mut p1 = ServerProfile::new("Amsterdam NL", BackendKind::Xray, "1.2.3.4", 443);
        p1.raw_link = Some(
            "vless://11111111-1111-4111-8111-111111111111@1.2.3.4:443?security=reality&pbk=abc&sni=example.com#Amsterdam%20NL".to_string(),
        );
        p1.last_latency_ms = Some(64);

        let mut p2 = ServerProfile::new("Frankfurt DE", BackendKind::SingBox, "5.6.7.8", 8443);
        p2.raw_link = Some("hy2://pass@5.6.7.8:8443#Frankfurt%20DE".to_string());
        p2.last_latency_ms = Some(29);

        let profiles_c =
            CString::new(serde_json::to_string(&vec![p1.clone(), p2.clone()]).expect("json"))
                .expect("cstring");
        let save_p = take_ffi_json(buster_save_profiles_json(profiles_c.as_ptr()));
        assert_eq!(save_p["ok"], json!(true));

        let load_p = take_ffi_json(buster_load_profiles_json());
        assert_eq!(load_p["ok"], json!(true));
        assert_eq!(load_p["data"][0]["name"], json!("Amsterdam NL"));

        // Fuzzy search synonym checks
        let q_nl = CString::new("гол").expect("cstring");
        let res_nl = take_ffi_json(buster_fuzzy_search_profiles(q_nl.as_ptr()));
        assert_eq!(res_nl["ok"], json!(true));
        assert_eq!(
            res_nl["data"]["matches"][0]["profile"]["name"],
            json!("Amsterdam NL")
        );

        let q_ks = CString::new("кс").expect("cstring");
        let res_ks = take_ffi_json(buster_fuzzy_search_profiles(q_ks.as_ptr()));
        assert!(res_ks["data"]["matched_toggles"]
            .as_array()
            .expect("array")
            .contains(&json!("kill_switch")));

        // Smart Connect selects lowest positive latency (29ms Frankfurt DE)
        let smart = take_ffi_json(buster_smart_connect_profile_json());
        assert_eq!(smart["ok"], json!(true));
        assert_eq!(smart["data"]["name"], json!("Frankfurt DE"));

        // VLESS must either configure xray.exe sidecar or fail explicitly (zero-fallback)
        let id_c = CString::new(p1.id.to_string()).expect("cstring");
        let build_resp = take_ffi_json(buster_build_connect_params_json(
            id_c.as_ptr(),
            true,
            false,
            false,
        ));
        if build_resp["ok"] == json!(true) {
            assert!(build_resp["data"]["connect_params"]["sidecar_config"]
                .as_str()
                .is_some());
        } else {
            let err_msg = build_resp["error"].as_str().unwrap_or_default();
            assert!(err_msg.contains("xray.exe") || err_msg.contains("missing"));
        }

        // Settings & toggle lock + MLP secret settings roundtrip even while tunnel_busy=true
        let mut settings = AppSettings {
            mlp_secret_unlocked: true,
            mlp_pony_companion_enabled: false,
            accent_theme: "twilight-sparkle".to_string(),
            ..AppSettings::default()
        };
        let settings_c =
            CString::new(serde_json::to_string(&settings).expect("json")).expect("cstring");
        assert_eq!(
            take_ffi_json(buster_save_settings_json(settings_c.as_ptr(), true))["ok"],
            json!(true)
        );
        let loaded_settings = take_ffi_json(buster_load_settings_json());
        assert_eq!(loaded_settings["ok"], json!(true));
        assert_eq!(loaded_settings["data"]["mlp_secret_unlocked"], json!(true));
        assert_eq!(
            loaded_settings["data"]["mlp_pony_companion_enabled"],
            json!(false)
        );
        assert_eq!(
            loaded_settings["data"]["accent_theme"],
            json!("twilight-sparkle")
        );

        settings.is_tun_enabled = true;
        let locked_c =
            CString::new(serde_json::to_string(&settings).expect("json")).expect("cstring");
        assert_eq!(
            take_ffi_json(buster_save_settings_json(locked_c.as_ptr(), true))["ok"],
            json!(false)
        );

        // Routing preset check
        let preset_c = CString::new("all_except_ru").expect("cstring");
        let preset_resp = take_ffi_json(buster_apply_routing_preset_json(preset_c.as_ptr()));
        assert_eq!(preset_resp["ok"], json!(true));

        // Conflict check
        let conflicts = take_ffi_json(buster_check_conflicts_json(true));
        assert_eq!(conflicts["ok"], json!(true));

        // Transition update.bat generation check
        let staging_dir = dir.join("upd").join("staging");
        let target_dir = dir.join("app");
        let s_c = CString::new(staging_dir.to_string_lossy().as_ref()).expect("cstring");
        let t_c = CString::new(target_dir.to_string_lossy().as_ref()).expect("cstring");
        let bat_resp = take_ffi_json(buster_prepare_transition_update_json(
            s_c.as_ptr(),
            t_c.as_ptr(),
            9999,
            true,
        ));
        assert_eq!(bat_resp["ok"], json!(true));
        let bat_path = PathBuf::from(bat_resp["data"]["bat_path"].as_str().expect("bat_path"));
        assert!(bat_path.is_file());

        // Server import (single + multi-line), favorite toggle, delete profile, and subscriptions roundtrip
        let multi_links = CString::new(
            "vless://22222222-2222-4222-8222-222222222222@9.9.9.9:443?security=reality&pbk=k1&sni=example.org#Imported%20NL\nhy2://pass@8.8.4.4:8443#Imported%20DE",
        )
        .expect("cstring");
        let imp_resp = take_ffi_json(buster_import_share_link_json(multi_links.as_ptr()));
        assert_eq!(imp_resp["ok"], json!(true));
        assert_eq!(imp_resp["data"]["imported"], json!(2));
        let imported_id = imp_resp["data"]["profile"]["id"]
            .as_str()
            .expect("imported profile id")
            .to_string();

        let imp_id_c = CString::new(imported_id.clone()).expect("cstring");
        let fav_resp = take_ffi_json(buster_toggle_favorite_profile_json(imp_id_c.as_ptr()));
        assert_eq!(fav_resp["ok"], json!(true));
        assert_eq!(fav_resp["data"]["is_favorite"], json!(true));

        let del_resp = take_ffi_json(buster_delete_profile_json(imp_id_c.as_ptr()));
        assert_eq!(del_resp["ok"], json!(true));
        assert_eq!(del_resp["data"]["deleted"], json!(true));

        let subs_resp = take_ffi_json(buster_load_subscriptions_json());
        assert_eq!(subs_resp["ok"], json!(true));
        assert_eq!(subs_resp["data"].as_array().expect("subs array").len(), 0);

        let bad_sub_url = CString::new("ftp://invalid-sub").expect("cstring");
        let bad_sub_resp = take_ffi_json(buster_add_subscription_json(
            bad_sub_url.as_ptr(),
            std::ptr::null(),
        ));
        assert_eq!(bad_sub_resp["ok"], json!(false));

        std::env::remove_var("BUSTERVPN_DATA_DIR");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn test_list_running_processes_and_split_tunneling_roundtrip() {
        let _guard = ENV_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let dir = std::env::temp_dir().join(format!("buster_ffi_split_{}", Uuid::new_v4()));
        std::fs::create_dir_all(&dir).expect("create temp dir");
        std::env::set_var("BUSTERVPN_DATA_DIR", &dir);

        let procs_resp = take_ffi_json(buster_list_running_processes_json());
        assert_eq!(procs_resp["ok"], json!(true));
        let procs = procs_resp["data"].as_array().expect("processes array");
        for proc_item in procs {
            assert!(proc_item["name"].is_string());
            assert!(proc_item["exe_name"]
                .as_str()
                .is_some_and(|s| s.to_ascii_lowercase().ends_with(".exe")));
        }

        let mut settings = AppSettings {
            bypass_local_networks: false,
            bypass_ru: false,
            block_quic: false,
            dns_profile: buster_core::models::DnsProfile::AdGuardAdBlock,
            ..Default::default()
        };
        settings.split_tunneling.enabled = true;
        settings.split_tunneling.mode = buster_core::models::SplitTunnelMode::ProxySelected;
        settings.split_tunneling.apps = vec!["discord.exe".into(), "chrome.exe".into()];
        settings.split_tunneling.proxy_apps = vec!["discord.exe".into(), "chrome.exe".into()];
        settings.split_tunneling.bypass_apps = vec!["steam.exe".into()];
        settings
            .routing_rules
            .push(buster_core::models::RoutingRule::new(
                "youtube.com",
                buster_core::models::RoutingMatchType::DomainSuffix,
                buster_core::models::RoutingAction::Proxy,
            ));

        let payload = CString::new(serde_json::to_string(&settings).unwrap()).unwrap();
        let save_resp = take_ffi_json(buster_save_settings_json(payload.as_ptr(), false));
        assert_eq!(save_resp["ok"], json!(true));

        let loaded_resp = take_ffi_json(buster_load_settings_json());
        assert_eq!(loaded_resp["ok"], json!(true));
        let loaded: AppSettings = serde_json::from_value(loaded_resp["data"].clone()).unwrap();
        assert!(!loaded.bypass_local_networks);
        assert!(!loaded.bypass_ru);
        assert!(!loaded.block_quic);
        assert_eq!(
            loaded.dns_profile,
            buster_core::models::DnsProfile::AdGuardAdBlock
        );
        assert!(loaded.split_tunneling.enabled);
        assert_eq!(
            loaded.split_tunneling.mode,
            buster_core::models::SplitTunnelMode::ProxySelected
        );
        assert_eq!(
            loaded.split_tunneling.apps,
            vec!["discord.exe", "chrome.exe"]
        );
        assert_eq!(loaded.split_tunneling.bypass_apps, vec!["steam.exe"]);
        assert_eq!(loaded.routing_rules.len(), 1);
        assert_eq!(loaded.routing_rules[0].value, "youtube.com");

        std::env::remove_var("BUSTERVPN_DATA_DIR");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn refresh_tick_is_opt_in_atomic_and_does_not_resurrect_deleted_records() {
        use std::io::{BufRead, BufReader, Write};
        let _guard = ENV_LOCK.lock().unwrap();
        let root = std::env::temp_dir().join(Uuid::new_v4().to_string());
        let old = std::env::var_os("BUSTERVPN_DATA_DIR");
        std::env::set_var("BUSTERVPN_DATA_DIR", &root);
        let rt = runtime().unwrap();
        let listener = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let mut sub = SubscriptionRecord::new(
            format!("http://{}/test", listener.local_addr().unwrap()),
            "Sample".into(),
        );
        sub.updated_at_utc -= chrono::Duration::hours(3);
        sub.profile_update_interval_hours = Some(2);
        let id = sub.id;
        let mut bad = SubscriptionRecord::new("invalid://secret".into(), "Other".into());
        bad.auto_update = false;
        rt.block_on(buster_windows::save_profiles_and_subscriptions(
            &root,
            &[],
            &[sub, bad],
        ))
        .unwrap();
        let tick = |force| take_ffi_json(buster_refresh_due_subscriptions_json(force));
        assert_eq!(
            tick(false),
            json!({"ok":true,"checked":2,"updated":0,"skipped":2,"failed":[]})
        );
        let settings = AppSettings {
            auto_update_subscriptions: true,
            ..AppSettings::default()
        };
        rt.block_on(SettingsStore::new(root.join("settings.json")).save(&settings))
            .unwrap();

        // On the second request delete the subscription while the response is pending.
        listener.set_nonblocking(true).unwrap();
        let responder = std::thread::spawn(move || {
            for delete in [false, true] {
                let deadline = std::time::Instant::now() + Duration::from_secs(8);
                let mut socket = loop {
                    match listener.accept() {
                        Ok((socket, _)) => break socket,
                        Err(e)
                            if e.kind() == std::io::ErrorKind::WouldBlock
                                && std::time::Instant::now() < deadline =>
                        {
                            std::thread::sleep(Duration::from_millis(10))
                        }
                        Err(e) => panic!("missing loopback request: {e}"),
                    }
                };
                socket.set_nonblocking(false).unwrap();
                socket
                    .set_read_timeout(Some(Duration::from_secs(5)))
                    .unwrap();
                for line in BufReader::new(&socket).lines() {
                    if line.unwrap().is_empty() {
                        break;
                    }
                }
                assert!(SUBSCRIPTIONS_LOCK.try_lock().is_ok());
                assert!(PROFILES_LOCK.try_lock().is_ok());
                assert!(SETTINGS_LOCK.try_lock().is_ok());
                if delete {
                    let uuid = CString::new(id.to_string()).unwrap();
                    assert_eq!(
                        take_ffi_json(buster_delete_subscription_json(uuid.as_ptr()))["ok"],
                        true
                    );
                }
                let body = "hy2://pass@203.0.113.11:443#profile";
                write!(socket,"HTTP/1.1 200 OK\r\nContent-Length: {}\r\nSubscription-UserInfo: Download=40; Upload=2; Total=100; expire=1000\r\nProfile-Update-Interval: 8\r\nConnection: close\r\n\r\n{body}",body.len()).unwrap();
            }
        });
        assert_eq!(
            tick(false),
            json!({"ok":true,"checked":2,"updated":1,"skipped":1,"failed":[]})
        );
        let data = take_ffi_json(buster_load_subscriptions_json());
        let summary = &data["data"][0];
        assert_eq!(summary["upload_bytes"], 2);
        assert_eq!(summary["download_bytes"], 40);
        assert_eq!(summary["remaining_bytes"], 58);
        assert_eq!(summary["is_expired"], true);
        assert_eq!(summary["expire_unix"], 1000);
        assert_eq!(summary["profile_update_interval_hours"], 8);
        assert_eq!(tick(false)["skipped"], 2);
        assert_eq!(
            take_ffi_json(buster_load_profiles_json())["data"][0]["subscription_id"],
            id.to_string()
        );
        let forced = tick(true);
        assert_eq!(forced["updated"], 0);
        assert_eq!(forced["failed"].as_array().unwrap().len(), 2);
        assert!(!forced.to_string().contains("secret"));
        responder.join().unwrap();
        assert_eq!(
            take_ffi_json(buster_load_profiles_json())["data"],
            json!([])
        );
        assert_eq!(
            take_ffi_json(buster_load_subscriptions_json())["data"]
                .as_array()
                .unwrap()
                .len(),
            1
        );
        if let Some(value) = old {
            std::env::set_var("BUSTERVPN_DATA_DIR", value)
        } else {
            std::env::remove_var("BUSTERVPN_DATA_DIR")
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn capabilities_and_custom_dns_are_validated_at_the_abi() {
        let _guard = ENV_LOCK.lock().unwrap();
        let root = std::env::temp_dir().join(Uuid::new_v4().to_string());
        let old = std::env::var_os("BUSTERVPN_DATA_DIR");
        std::env::set_var("BUSTERVPN_DATA_DIR", &root);
        std::fs::create_dir_all(root.join("runtime")).unwrap();
        std::fs::write(root.join("runtime").join(ADBLOCK_SRS), b"mock").unwrap();
        let caps = take_ffi_json(buster_get_feature_capabilities_json());
        assert_eq!(
            caps["dns_presets"],
            json!(["Default", "Cloudflare", "Quad9", "AdGuard", "Custom"])
        );
        assert_eq!(caps["adblock_ruleset_present"], true);
        let invalid =
            c"{\"dns_preset\":\"Custom\",\"custom_dns_servers\":[\"https://name.test/dns-query\"]}";
        assert_eq!(
            take_ffi_json(buster_save_settings_json(invalid.as_ptr(), false))["ok"],
            false
        );
        assert!(!root.join("settings.json").exists());
        let preset = c"{\"dns_preset\":\"Quad9\"}";
        assert_eq!(
            take_ffi_json(buster_save_settings_json(preset.as_ptr(), true))["ok"],
            false
        );
        assert_eq!(
            take_ffi_json(buster_save_settings_json(preset.as_ptr(), false))["ok"],
            true
        );
        let profile = c"hy2://pass@203.0.113.11:443#profile";
        let result = take_ffi_json(buster_import_share_link_json(profile.as_ptr()));
        let id = CString::new(result["data"]["profile"]["id"].as_str().unwrap()).unwrap();
        let result = take_ffi_json(buster_build_connect_params_json(
            id.as_ptr(),
            true,
            false,
            false,
        ));
        let params = &result["data"]["connect_params"];
        assert_eq!(params["dns_servers"], json!(["9.9.9.9", "149.112.112.112"]));
        let config: Value =
            serde_json::from_str(params["config_content"].as_str().unwrap()).unwrap();
        assert_eq!(config["dns"]["servers"][0]["server"], "9.9.9.9");
        if let Some(value) = old {
            std::env::set_var("BUSTERVPN_DATA_DIR", value)
        } else {
            std::env::remove_var("BUSTERVPN_DATA_DIR")
        }
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn subscription_delete_rolls_back_through_ffi() {
        use std::os::windows::fs::OpenOptionsExt;
        let _guard = ENV_LOCK.lock().unwrap();
        let dir = std::env::temp_dir().join(Uuid::new_v4().to_string());
        let record = SubscriptionRecord::new("https://example.invalid/test".into(), "Test".into());
        let id = CString::new(record.id.to_string()).unwrap();
        let mut profile = ServerProfile::new("Test", BackendKind::Xray, "example.org", 443);
        profile.raw_link = Some("vless://test@example.org:443".into());
        profile.subscription_id = Some(record.id);
        runtime()
            .unwrap()
            .block_on(buster_windows::save_profiles_and_subscriptions(
                &dir,
                &[profile],
                &[record],
            ))
            .unwrap();
        let lock = std::fs::OpenOptions::new()
            .read(true)
            .share_mode(1)
            .open(dir.join("subscriptions.dat"))
            .unwrap();
        let old = std::env::var_os("BUSTERVPN_DATA_DIR");
        std::env::set_var("BUSTERVPN_DATA_DIR", &dir);
        let failure = take_ffi_json(buster_delete_subscription_json(id.as_ptr()));
        drop(lock);
        let profiles = take_ffi_json(buster_load_profiles_json());
        let success = take_ffi_json(buster_delete_subscription_json(id.as_ptr()));
        let remaining = take_ffi_json(buster_load_subscriptions_json());
        if let Some(value) = old {
            std::env::set_var("BUSTERVPN_DATA_DIR", value);
        } else {
            std::env::remove_var("BUSTERVPN_DATA_DIR");
        }
        assert_eq!(failure["ok"], false);
        assert_eq!(profiles["data"][0]["name"], "Test");
        assert_eq!(success["data"]["removed_profiles"], 1);
        assert_eq!(remaining["data"], json!([]));
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn stage_one_ffi_warnings_and_invalid_export_path() {
        let dir = std::env::temp_dir().join(Uuid::new_v4().to_string());
        std::fs::create_dir(&dir).unwrap();
        let path = dir.join("settings.json");
        std::fs::write(&path, [0xff]).unwrap();
        runtime()
            .unwrap()
            .block_on(SettingsStore::new(path).load())
            .unwrap();
        let warnings = take_ffi_json(buster_take_storage_warnings_json());
        assert!(Path::new(warnings[0]["backup_path"].as_str().unwrap()).is_file());
        assert_eq!(
            take_ffi_json(buster_take_storage_warnings_json()),
            json!([])
        );
        let bad_path = [0xffu8, 0];
        let error = take_ffi_json(buster_export_diagnostics_zip_json(bad_path.as_ptr().cast()));
        assert_eq!(error["ok"], false);
        assert!(error["error"].is_string());
        std::fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn test_manifest_urls_and_header_exports_match() {
        assert_eq!(
            PRIMARY_MANIFEST_URL,
            "https://vpn.buster.gripe/updates/manifest.json"
        );
        assert_eq!(
            FALLBACK_MANIFEST_URL,
            "https://buster.gripe/updates/manifest.json"
        );

        let header = include_str!("../include/buster_ffi.h");
        for symbol in [
            "buster_free_string",
            "buster_load_profiles_json",
            "buster_save_profiles_json",
            "buster_load_settings_json",
            "buster_save_settings_json",
            "buster_parse_share_link_json",
            "buster_build_connect_params_json",
            "buster_wininet_proxy_enable",
            "buster_wininet_proxy_disable",
            "buster_check_update_json",
            "buster_prepare_native_update_json",
            "buster_download_update_json",
            "buster_extract_update_json",
            "buster_verify_cores_json",
            "buster_update_cores_json",
            "buster_fetch_ip_info_json",
            "buster_fuzzy_search_profiles",
            "buster_ping_all_profiles_json",
            "buster_smart_connect_profile_json",
            "buster_apply_routing_preset_json",
            "buster_fetch_diagnostics_json",
            "buster_check_conflicts_json",
            "buster_maintenance_action_json",
            "buster_prepare_transition_update_json",
            "buster_import_share_link_json",
            "buster_delete_profile_json",
            "buster_toggle_favorite_profile_json",
            "buster_load_subscriptions_json",
            "buster_add_subscription_json",
            "buster_update_subscription_json",
            "buster_delete_subscription_json",
            "buster_list_running_processes_json",
            "buster_take_storage_warnings_json",
            "buster_export_diagnostics_zip_json",
            "buster_refresh_due_subscriptions_json",
            "buster_get_feature_capabilities_json",
        ] {
            assert!(
                header.contains(symbol),
                "buster_ffi.h missing declaration for {}",
                symbol
            );
        }
    }
}
