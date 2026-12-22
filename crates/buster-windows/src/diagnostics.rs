//! Windows conflict detection and maintenance helpers.

use std::path::Path;

use serde::{Deserialize, Serialize};

use crate::error::WindowsError;
use crate::firewall::{list_present_kill_switch_rules, FirewallKillSwitch};
use crate::ipc::{WindowsServiceManager, WindowsServiceState};
use crate::proxy::SystemProxyManager;
use crate::routes::flush_dns_cache;
use crate::running_processes::find_running_processes_by_names;

const CONFLICTING_PROCESS_NAMES: &[&str] = &["tailscaled.exe", "ag_dns.exe"];

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ConflictReport {
    pub conflicting_processes: Vec<String>,
    #[serde(default)]
    pub active_kill_switch_rules: Vec<String>,
    pub orphaned_kill_switch_rules: Vec<String>,
    pub service_state: WindowsServiceState,
    pub has_conflicts: bool,
}

/// Checks for third-party VPN/DNS software conflicts and distinguishes active vs orphaned Kill Switch rules.
pub fn check_system_conflicts(tunnel_active: bool) -> anyhow::Result<ConflictReport> {
    let conflicting_processes =
        find_running_processes_by_names(CONFLICTING_PROCESS_NAMES).unwrap_or_default();

    let present_rules = list_present_kill_switch_rules();
    let (active_kill_switch_rules, orphaned_kill_switch_rules) = if tunnel_active {
        (present_rules, Vec::new())
    } else {
        (Vec::new(), present_rules)
    };

    let service_state = WindowsServiceManager::query_status()?;
    let has_conflicts =
        !conflicting_processes.is_empty() || !orphaned_kill_switch_rules.is_empty();

    Ok(ConflictReport {
        conflicting_processes,
        active_kill_switch_rules,
        orphaned_kill_switch_rules,
        service_state,
        has_conflicts,
    })
}

/// Locates `buster-service.exe` in standard install or development locations.
fn find_service_executable() -> Option<std::path::PathBuf> {
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            let sibling = dir.join("buster-service.exe");
            if sibling.is_file() {
                return Some(sibling);
            }
            for ancestor in dir.ancestors().take(5) {
                let target_bin = ancestor.join("target").join("release").join("buster-service.exe");
                if target_bin.is_file() {
                    return Some(target_bin);
                }
            }
        }
    }
    for candidate in [
        r"C:\Program Files\BusterVPN\buster-service.exe",
        r"C:\BUSTERVPN\antivpnv2\target\release\buster-service.exe",
    ] {
        let p = std::path::Path::new(candidate);
        if p.is_file() {
            return Some(p.to_path_buf());
        }
    }
    None
}

/// Executes a blocking maintenance action (`install_service`, `start_service`, `restart_service`,
/// `flush_dns_wininet`, `clean_killswitch_rules`, `enable_autostart`, or `disable_autostart`).
pub fn run_maintenance_action(action: &str, app_data_dir: &Path) -> Result<String, WindowsError> {
    match action.trim().to_ascii_lowercase().as_str() {
        "install_service" => {
            let svc_exe = find_service_executable().ok_or_else(|| {
                WindowsError::ProcessStart("Не найден buster-service.exe для установки службы".to_string())
            })?;
            WindowsServiceManager::install_service(&svc_exe).map_err(|e| {
                WindowsError::ProcessStart(format!(
                    "Не удалось установить BusterVPNService: {:#}",
                    e
                ))
            })?;
            WindowsServiceManager::start_service()
                .map_err(|e| WindowsError::ProcessStart(format!("{e:#}")))?;
            Ok(format!(
                "Служба BusterVPNService установлена ({})",
                svc_exe.display()
            ))
        }
        "start_service" => {
            WindowsServiceManager::start_service().map_err(|e| {
                WindowsError::ProcessStart(format!(
                    "Не удалось запустить BusterVPNService: {:#}",
                    e
                ))
            })?;
            Ok("Служба BusterVPNService запущена".to_string())
        }
        "restart_service" => {
            WindowsServiceManager::restart_service()
                .map_err(|e| WindowsError::ProcessStart(format!("{e:#}")))?;
            Ok("BusterVPNService restart requested".to_string())
        }
        "flush_dns_wininet" => {
            flush_dns_cache()?;
            SystemProxyManager::new(app_data_dir.join("proxy_journal.json")).force_reset()?;
            Ok("Flushed DNS cache and reset WinINET proxy".to_string())
        }
        "clean_killswitch_rules" => {
            // The service owns the firewall journal in ProgramData, not the UI data folder.
            let root = std::env::var_os("ProgramData")
                .map(std::path::PathBuf::from)
                .unwrap_or_else(|| std::path::PathBuf::from(r"C:\ProgramData"));
            FirewallKillSwitch::new(root.join("BusterVPN").join("killswitch_journal.json"))
                .disable()?;
            Ok("Cleaned up BusterVPN_KS_* firewall rules".to_string())
        }
        "enable_autostart" => {
            crate::autostart::enable_autostart(None)?;
            Ok("Автозапуск с Windows включён".to_string())
        }
        "disable_autostart" => {
            crate::autostart::disable_autostart()?;
            Ok("Автозапуск с Windows отключён".to_string())
        }
        other => Err(WindowsError::ProcessStart(format!(
            "Unknown maintenance action '{}'",
            other
        ))),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_check_system_conflicts_returns_report() {
        let rep = check_system_conflicts(true).unwrap();
        assert!(rep.orphaned_kill_switch_rules.is_empty());
    }

    #[test]
    fn test_run_maintenance_unknown_action_returns_err() {
        let err = run_maintenance_action("nonexistent_action", Path::new("."))
            .expect_err("unknown action should fail");
        assert!(err.to_string().contains("Unknown maintenance action"));
    }
}
