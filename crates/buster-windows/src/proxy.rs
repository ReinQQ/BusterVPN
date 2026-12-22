use std::os::windows::process::CommandExt;
use std::path::PathBuf;
use std::process::Command;
use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use windows::Win32::Networking::WinInet::{
    InternetSetOptionW, INTERNET_OPTION_REFRESH, INTERNET_OPTION_SETTINGS_CHANGED,
};
use winreg::enums::{HKEY_CURRENT_USER, KEY_READ, KEY_WRITE};
use winreg::RegKey;
use crate::error::WindowsError;

pub const DEFAULT_SOCKS_PORT: u16 = 10808;
pub const DEFAULT_HTTP_PORT: u16 = 10809;

const CREATE_NO_WINDOW: u32 = 0x08000000;
const INTERNET_SETTINGS_KEY: &str = r"Software\Microsoft\Windows\CurrentVersion\Internet Settings";

static PROXY_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

fn optional<T>(value: std::io::Result<T>) -> std::io::Result<Option<T>> {
    match value {
        Ok(v) => Ok(Some(v)),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e),
    }
}

enum ProxyAction {
    Restore(ProxyBackupJournal),
    ForceReset,
}

pub const DEFAULT_BYPASS_ENTRIES: &[&str] = &[
    "<local>",
    "localhost",
    "127.*",
    "10.*",
    "172.16.*",
    "172.17.*",
    "172.18.*",
    "172.19.*",
    "172.20.*",
    "172.21.*",
    "172.22.*",
    "172.23.*",
    "172.24.*",
    "172.25.*",
    "172.26.*",
    "172.27.*",
    "172.28.*",
    "172.29.*",
    "172.30.*",
    "172.31.*",
    "192.168.*",
];

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ProxyBackupJournal {
    pub proxy_enable: Option<u32>,
    pub proxy_server: Option<String>,
    pub proxy_override: Option<String>,
    pub auto_config_url: Option<String>,
    pub auto_detect: Option<u32>,
    pub applied_proxy_server: String,
    pub applied_at_utc: DateTime<Utc>,
}

#[derive(Debug, Clone)]
pub struct SystemProxySettings {
    pub socks_port: Option<u16>,
    pub http_port: Option<u16>,
    pub bypass_entries: Vec<String>,
}

impl Default for SystemProxySettings {
    fn default() -> Self {
        Self {
            socks_port: Some(DEFAULT_SOCKS_PORT),
            http_port: Some(DEFAULT_HTTP_PORT),
            bypass_entries: DEFAULT_BYPASS_ENTRIES.iter().map(|s| s.to_string()).collect(),
        }
    }
}

pub struct SystemProxyManager {
    journal_path: PathBuf,
}

impl SystemProxyManager {
    pub fn new(journal_path: impl Into<PathBuf>) -> Self {
        Self {
            journal_path: journal_path.into(),
        }
    }

    /// Formats the proxy server string based on configured ports.
    /// Example: "http=127.0.0.1:10809;https=127.0.0.1:10809;socks=127.0.0.1:10808"
    pub fn format_proxy_server(socks_port: Option<u16>, http_port: Option<u16>) -> String {
        let mut parts = Vec::new();
        if let Some(http) = http_port {
            parts.push(format!("http=127.0.0.1:{}", http));
            parts.push(format!("https=127.0.0.1:{}", http));
        }
        if let Some(socks) = socks_port {
            parts.push(format!("socks=127.0.0.1:{}", socks));
        }
        if parts.is_empty() {
            format!("127.0.0.1:{}", DEFAULT_HTTP_PORT)
        } else {
            parts.join(";")
        }
    }

    /// Enables the system proxy and saves an atomic recovery journal.
    pub fn enable(&self, settings: &SystemProxySettings) -> Result<(), WindowsError> {
        let proxy_server = Self::format_proxy_server(settings.socks_port, settings.http_port);
        let proxy_override = if settings.bypass_entries.is_empty() {
            DEFAULT_BYPASS_ENTRIES.join(";")
        } else {
            settings.bypass_entries.join(";")
        };

        let hkcu = RegKey::predef(HKEY_CURRENT_USER);
        let (key, _) = hkcu.create_subkey(INTERNET_SETTINGS_KEY)?;

        let _guard = PROXY_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        self.restore_internal(false, Self::apply_action)?;

        // Snapshot current user settings before modifying
        let backup = ProxyBackupJournal {
            proxy_enable: optional(key.get_value("ProxyEnable"))?,
            proxy_server: optional(key.get_value("ProxyServer"))?,
            proxy_override: optional(key.get_value("ProxyOverride"))?,
            auto_config_url: optional(key.get_value("AutoConfigURL"))?,
            auto_detect: optional(key.get_value("AutoDetect"))?,
            applied_proxy_server: proxy_server.clone(),
            applied_at_utc: Utc::now(),
        };

        // Write journal to disk atomically
        self.write_journal(&backup)?;

        // Apply new proxy settings to Windows Registry
        key.set_value("ProxyEnable", &1u32)?;
        key.set_value("ProxyServer", &proxy_server)?;
        key.set_value("ProxyOverride", &proxy_override)?;

        // Disable PAC and WPAD temporarily while VPN proxy is active
        optional(key.delete_value("AutoConfigURL"))?;
        key.set_value("AutoDetect", &0u32)?;

        // Notify WinINET consumers (Edge, Chrome, System services) immediately
        Self::notify_wininet()?;

        tracing::info!("System proxy enabled: {}", proxy_server);
        Ok(())
    }

    pub fn disable(&self) -> Result<(), WindowsError> {
        self.recover_if_needed().map(|_| ())
    }

    pub fn recover_if_needed(&self) -> Result<bool, WindowsError> {
        let _guard = PROXY_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        self.restore_internal(false, Self::apply_action)
    }

    /// Explicit maintenance only. Never infer ownership from a loopback address.
    pub fn force_reset(&self) -> Result<(), WindowsError> {
        let _guard = PROXY_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        self.restore_internal(true, Self::apply_action).map(|_| ())
    }

    fn restore_internal(
        &self,
        force: bool,
        apply: impl FnOnce(ProxyAction) -> Result<(), WindowsError>,
    ) -> Result<bool, WindowsError> {
        if force {
            apply(ProxyAction::ForceReset)?;
        } else if let Some(content) = optional(std::fs::read(&self.journal_path))? {
            let backup = serde_json::from_slice(&content)
                .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;
            apply(ProxyAction::Restore(backup))?;
        } else {
            return Ok(false);
        }
        optional(std::fs::remove_file(&self.journal_path))?;
        Ok(true)
    }

    fn apply_action(action: ProxyAction) -> Result<(), WindowsError> {
        let hkcu = RegKey::predef(HKEY_CURRENT_USER);
        let key = hkcu.open_subkey_with_flags(INTERNET_SETTINGS_KEY, KEY_READ | KEY_WRITE)?;
        match action {
            ProxyAction::Restore(backup) => {
                let current: Option<String> = optional(key.get_value("ProxyServer"))?;
                if current.as_deref() != Some(&backup.applied_proxy_server)
                    && current != backup.proxy_server
                {
                    tracing::info!("Proxy changed outside BusterVPN, leaving user settings intact");
                    return Ok(());
                }
                fn restore<T: winreg::types::ToRegValue>(
                    key: &RegKey,
                    name: &str,
                    value: Option<T>,
                ) -> std::io::Result<()> {
                    match value {
                        Some(value) => key.set_value(name, &value),
                        None => optional(key.delete_value(name)).map(|_| ()),
                    }
                }
                restore(&key, "ProxyServer", backup.proxy_server)?;
                restore(&key, "ProxyOverride", backup.proxy_override)?;
                restore(&key, "AutoConfigURL", backup.auto_config_url)?;
                restore(&key, "AutoDetect", backup.auto_detect)?;
                restore(&key, "ProxyEnable", backup.proxy_enable)?;
            }
            ProxyAction::ForceReset => {
                key.set_value("ProxyEnable", &0u32)?;
                key.set_value("ProxyServer", &"")?;
                key.set_value("ProxyOverride", &"")?;
                let status = Command::new("netsh")
                    .args(["winhttp", "reset", "proxy"])
                    .creation_flags(CREATE_NO_WINDOW)
                    .status()?;
                if !status.success() {
                    return Err(std::io::Error::other(format!("WinHTTP reset: {status}")).into());
                }
            }
        }
        Self::notify_wininet()
    }

    fn write_journal(&self, backup: &ProxyBackupJournal) -> Result<(), WindowsError> {
        if let Some(parent) = self.journal_path.parent() {
            std::fs::create_dir_all(parent)?;
        }

        let temp_path = self.journal_path.with_extension("tmp");
        let json = serde_json::to_string_pretty(backup)
            .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;

        std::fs::write(&temp_path, json)?;
        std::fs::rename(&temp_path, &self.journal_path)?;
        Ok(())
    }

    /// Notifies WinINET to refresh options immediately without rebooting or restarting browsers.
    pub fn notify_wininet() -> Result<(), WindowsError> {
        // SAFETY: Both global WinINET notifications take a null buffer of length zero.
        unsafe {
            InternetSetOptionW(None, INTERNET_OPTION_SETTINGS_CHANGED, None, 0)?;
            InternetSetOptionW(None, INTERNET_OPTION_REFRESH, None, 0)?;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_format_proxy_server() {
        let formatted = SystemProxyManager::format_proxy_server(Some(10808), Some(10809));
        assert_eq!(
            formatted,
            "http=127.0.0.1:10809;https=127.0.0.1:10809;socks=127.0.0.1:10808"
        );
    }

    #[test]
    fn journal_restore_and_explicit_reset_are_exclusive() {
        let path = std::env::temp_dir().join(format!("proxy-test-{}.json", std::process::id()));
        let manager = SystemProxyManager::new(&path);
        let backup = ProxyBackupJournal {
            proxy_enable: Some(1),
            proxy_server: Some("example:8080".into()),
            proxy_override: None,
            auto_config_url: None,
            auto_detect: None,
            applied_proxy_server: "127.0.0.1:8080".into(),
            applied_at_utc: Utc::now(),
        };
        manager.write_journal(&backup).unwrap();
        assert!(manager
            .restore_internal(false, |_| Err(std::io::Error::other("busy").into()))
            .is_err());
        assert!(path.exists());
        assert!(manager
            .restore_internal(false, |action| {
                let ProxyAction::Restore(saved) = action else {
                    panic!("unexpected reset")
                };
                assert_eq!(saved.proxy_server, backup.proxy_server);
                Ok(())
            })
            .unwrap());
        assert!(!path.exists());
        assert!(!manager
            .restore_internal(false, |_| panic!("no journal"))
            .unwrap());
        std::fs::write(&path, b"broken").unwrap();
        assert!(manager
            .restore_internal(false, |_| panic!("invalid journal"))
            .is_err());
        assert!(path.exists());
        manager
            .restore_internal(true, |action| {
                assert!(matches!(action, ProxyAction::ForceReset));
                Ok(())
            })
            .unwrap();
    }

    #[test]
    #[ignore = "changes the live Windows proxy"]
    fn test_disable_system_proxy_guaranteed() {
        let res = SystemProxyManager::new(std::env::temp_dir().join("proxy-live-test.json"))
            .force_reset();
        assert!(res.is_ok());

        let hkcu = RegKey::predef(HKEY_CURRENT_USER);
        if let Ok(key) = hkcu.open_subkey_with_flags(INTERNET_SETTINGS_KEY, KEY_READ) {
            let enabled: u32 = key.get_value("ProxyEnable").unwrap_or(1);
            assert_eq!(enabled, 0);
            let server: String = key.get_value("ProxyServer").unwrap_or_default();
            assert_eq!(server, "");
        }
    }
}
