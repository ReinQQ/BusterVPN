//! Application settings models and defaults.

use crate::models::{DnsProfile, RoutingMode, RoutingRule, SplitTunnelingConfig};
use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct AppSettings {
    #[serde(default = "default_routing_mode")]
    pub last_routing_mode: RoutingMode,

    #[serde(default)]
    pub is_tun_enabled: bool,

    #[serde(default = "default_true")]
    pub is_system_proxy_enabled: bool,

    #[serde(default = "default_true")]
    pub bypass_local_networks: bool,

    #[serde(default = "default_true")]
    pub bypass_ru: bool,

    #[serde(default = "default_true")]
    pub block_quic: bool,

    #[serde(default)]
    pub routing_rules: Vec<RoutingRule>,

    #[serde(default)]
    pub split_tunneling: SplitTunnelingConfig,

    #[serde(default)]
    pub dns_profile: DnsProfile,

    #[serde(default)]
    pub kill_switch: bool,

    #[serde(default)]
    pub start_with_windows: bool,

    #[serde(default = "default_true")]
    pub minimize_to_tray: bool,

    #[serde(default = "default_true")]
    pub enable_ip_lookup: bool,

    #[serde(default)]
    pub hide_ip: bool,

    #[serde(default = "default_language")]
    pub language: String,

    #[serde(default = "default_accent_theme")]
    pub accent_theme: String,

    #[serde(default)]
    pub mlp_secret_unlocked: bool,

    #[serde(default = "default_true")]
    pub mlp_pony_companion_enabled: bool,

    #[serde(default)]
    pub last_profile_id: Option<Uuid>,

    #[serde(default)]
    pub auto_connect_service_boot: bool,

    #[serde(default = "Utc::now")]
    pub updated_at_utc: DateTime<Utc>,
}

fn default_routing_mode() -> RoutingMode {
    RoutingMode::SystemProxy
}

fn default_true() -> bool {
    true
}

fn default_language() -> String {
    "ru".to_string()
}

fn default_accent_theme() -> String {
    "cyber-indigo".to_string()
}

impl Default for AppSettings {
    fn default() -> Self {
        Self {
            last_routing_mode: RoutingMode::SystemProxy,
            is_tun_enabled: false,
            is_system_proxy_enabled: true,
            bypass_local_networks: true,
            bypass_ru: true,
            block_quic: true,
            routing_rules: Vec::new(),
            split_tunneling: SplitTunnelingConfig::default(),
            dns_profile: DnsProfile::default(),
            kill_switch: false,
            start_with_windows: false,
            minimize_to_tray: true,
            enable_ip_lookup: true,
            hide_ip: false,
            language: "ru".to_string(),
            accent_theme: "cyber-indigo".to_string(),
            mlp_secret_unlocked: false,
            mlp_pony_companion_enabled: true,
            last_profile_id: None,
            auto_connect_service_boot: false,
            updated_at_utc: Utc::now(),
        }
    }
}

impl AppSettings {
    /// Computes the effective routing mode based on independent switches.
    pub fn effective_routing_mode(&self) -> RoutingMode {
        RoutingMode::from_switches(self.is_tun_enabled, self.is_system_proxy_enabled)
    }
}

/// Rejects changes to TUN, System Proxy, Kill Switch, or routing mode while the tunnel is busy.
pub fn validate_network_mode_change(
    current: &AppSettings,
    next: &AppSettings,
    tunnel_busy: bool,
) -> Result<(), String> {
    if !tunnel_busy {
        return Ok(());
    }

    let network_mode_changed = next.is_tun_enabled != current.is_tun_enabled
        || next.is_system_proxy_enabled != current.is_system_proxy_enabled
        || next.kill_switch != current.kill_switch
        || next.last_routing_mode != current.last_routing_mode
        || next.effective_routing_mode() != current.effective_routing_mode();

    if network_mode_changed {
        return Err(
            "Cannot change TUN, System Proxy, Kill Switch, or routing mode while VPN is active. Disconnect VPN first."
                .to_string(),
        );
    }

    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_settings_backward_compat_unknown_fields() {
        let json = r#"{"is_tun_enabled":true,"legacy_removed_field":123,"language":"en"}"#;
        let parsed: AppSettings = serde_json::from_str(json).expect("deserialize legacy settings");
        assert!(parsed.is_tun_enabled);
        assert!(parsed.is_system_proxy_enabled);
        assert_eq!(parsed.language, "en");
        assert!(!parsed.mlp_secret_unlocked);
        assert!(parsed.mlp_pony_companion_enabled);
    }

    #[test]
    fn test_validate_network_mode_change_guard() {
        let current = AppSettings::default();
        let mut changed_tun = current.clone();
        changed_tun.is_tun_enabled = !current.is_tun_enabled;
        assert!(validate_network_mode_change(&current, &changed_tun, true).is_err());
        assert!(validate_network_mode_change(&current, &changed_tun, false).is_ok());

        let mut changed_proxy = current.clone();
        changed_proxy.is_system_proxy_enabled = !current.is_system_proxy_enabled;
        assert!(validate_network_mode_change(&current, &changed_proxy, true).is_err());

        let mut changed_ks = current.clone();
        changed_ks.kill_switch = !current.kill_switch;
        assert!(validate_network_mode_change(&current, &changed_ks, true).is_err());
        assert!(validate_network_mode_change(&current, &changed_ks, false).is_ok());

        let mut changed_mode = current.clone();
        changed_mode.last_routing_mode = RoutingMode::LocalOnly;
        assert!(validate_network_mode_change(&current, &changed_mode, true).is_err());

        let mut non_network = current.clone();
        non_network.language = "en".to_string();
        non_network.minimize_to_tray = false;
        non_network.mlp_secret_unlocked = true;
        non_network.mlp_pony_companion_enabled = false;
        non_network.accent_theme = "twilight-sparkle".to_string();
        assert!(validate_network_mode_change(&current, &non_network, true).is_ok());
    }
}
