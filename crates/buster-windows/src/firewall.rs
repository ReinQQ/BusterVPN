use std::collections::HashSet;
use std::net::IpAddr;
use std::path::{Path, PathBuf};
use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use windows::core::{BSTR, PCWSTR};
use windows::Win32::Foundation::{RPC_E_CHANGED_MODE, S_FALSE, S_OK, VARIANT_FALSE, VARIANT_TRUE};
use windows::Win32::NetworkManagement::WindowsFirewall::{
    INetFwPolicy2, INetFwRule, INetFwRules, NetFwPolicy2, NetFwRule,
    NET_FW_ACTION, NET_FW_ACTION_ALLOW, NET_FW_ACTION_BLOCK,
    NET_FW_IP_PROTOCOL_ANY, NET_FW_IP_PROTOCOL_TCP, NET_FW_IP_PROTOCOL_UDP,
    NET_FW_PROFILE2_ALL, NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC,
    NET_FW_PROFILE_TYPE2, NET_FW_RULE_DIR_OUT,
};
use windows::Win32::System::Com::{
    CoCreateInstance, CoInitializeEx, CoUninitialize, CLSCTX_INPROC_SERVER, COINIT_MULTITHREADED,
};
use crate::error::WindowsError;
use crate::routes::is_elevated;

pub const KS_RULE_ALLOW_LOOPBACK: &str = "BusterVPN_KS_AllowLoopback";
pub const KS_RULE_ALLOW_SERVER: &str = "BusterVPN_KS_AllowServer";
pub const KS_RULE_ALLOW_TUN: &str = "BusterVPN_KS_AllowTun";
pub const KS_RULE_BLOCK_ALL: &str = "BusterVPN_KS_BlockAll";
pub const KS_RULE_CORE: &str = "BusterVPN_KS_Core";
pub const KS_RULE_SIDECAR: &str = "BusterVPN_KS_Sidecar";
pub const KS_RULE_LOOPBACK: &str = "BusterVPN_KS_Loopback";
pub const KS_RULE_SERVER: &str = "BusterVPN_KS_Server";
pub const KS_RULE_DNS_UDP: &str = "BusterVPN_KS_DNS_UDP";
pub const KS_RULE_DNS_TCP: &str = "BusterVPN_KS_DNS_TCP";
pub const KS_RULE_DHCP: &str = "BusterVPN_KS_DHCP";

pub const KS_ALL_RULE_NAMES: &[&str] = &[
    KS_RULE_ALLOW_LOOPBACK,
    KS_RULE_ALLOW_SERVER,
    KS_RULE_ALLOW_TUN,
    KS_RULE_BLOCK_ALL,
    KS_RULE_CORE,
    KS_RULE_SIDECAR,
    KS_RULE_LOOPBACK,
    KS_RULE_SERVER,
    KS_RULE_DNS_UDP,
    KS_RULE_DNS_TCP,
    KS_RULE_DHCP,
];

const PROFILES: &[NET_FW_PROFILE_TYPE2] = &[
    NET_FW_PROFILE2_DOMAIN,
    NET_FW_PROFILE2_PRIVATE,
    NET_FW_PROFILE2_PUBLIC,
];

const MAX_DUPLICATE_RULE_REMOVALS: usize = 16;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct KillSwitchJournal {
    pub domain_action: i32,
    pub private_action: i32,
    pub public_action: i32,
    pub enabled_at_utc: DateTime<Utc>,
}

pub struct FirewallKillSwitch {
    journal_path: PathBuf,
}

impl FirewallKillSwitch {
    pub fn new(journal_path: impl Into<PathBuf>) -> Self {
        Self {
            journal_path: journal_path.into(),
        }
    }

    /// Enables the fail-closed Kill Switch using only `core_executable`.
    pub fn enable(
        &self,
        core_executable: Option<&Path>,
        server_ips: &[String],
    ) -> Result<(), WindowsError> {
        self.enable_with_sidecar(core_executable, None, server_ips)
    }

    /// Enables the fail-closed Kill Switch with optional sidecar core (`xray.exe`):
    /// 1. Cleans up any existing `BusterVPN_KS_*` rules first.
    /// 2. Snapshots pre-existing profile default outbound actions atomically.
    /// 3. Adds narrowly-scoped allow rules (Loopback, DHCP, VPN Server IP(s), TUN subnet,
    ///    core & sidecar executables, and svchost DNS).
    /// 4. Sets default outbound action for Domain/Private/Public profiles to `NET_FW_ACTION_BLOCK`.
    /// 5. Performs atomic rollback on any partial failure so no broken rules remain active.
    pub fn enable_with_sidecar(
        &self,
        core_executable: Option<&Path>,
        sidecar_executable: Option<&Path>,
        server_ips: &[String],
    ) -> Result<(), WindowsError> {
        let _com = ComGuard::new()?;

        // Keep all COM interface lifetimes inside an inner block so they are released
        // strictly before `_com` calls `CoUninitialize()`.
        (|| -> Result<(), WindowsError> {
            // SAFETY: ComGuard owns this apartment and outlives the policy and rules.
            unsafe {
                let policy: INetFwPolicy2 = CoCreateInstance(&NetFwPolicy2, None, CLSCTX_INPROC_SERVER)
                    .map_err(|e| diagnose_firewall_error("CoCreateInstance(NetFwPolicy2)", &e))?;
                let rules: INetFwRules = policy
                    .Rules()
                    .map_err(|e| diagnose_firewall_error("INetFwPolicy2::Rules", &e))?;

                let mut any_profile_enabled = false;
                for profile in PROFILES {
                    if let Ok(enabled) = policy.get_FirewallEnabled(*profile) {
                        if enabled != VARIANT_FALSE {
                            any_profile_enabled = true;
                        }
                    }
                }
                if !any_profile_enabled {
                    tracing::warn!(
                        "Windows Defender Firewall appears disabled across Domain/Private/Public profiles \
                         (may be overridden by third-party security software); Kill Switch rules may not enforce traffic blocking"
                    );
                }

                // Snapshot pre-existing defaults, preserving any prior valid journal so a retry
                // after an interrupted session never locks in NET_FW_ACTION_BLOCK as the baseline.
                let journal_existed = self.journal_path.try_exists()?;
                let journal = self.snapshot_or_reuse_journal(&policy)?;
                if !journal_existed {
                    self.write_journal(&journal)?;
                }

                // Always remove stale or duplicate BusterVPN_KS_* rules before creating new ones.
                self.cleanup_rules_internal(&rules)?;

                let apply_res = self.apply_rules_and_block(
                    &policy,
                    &rules,
                    core_executable,
                    sidecar_executable,
                    server_ips,
                );

                if let Err(err) = apply_res {
                    tracing::error!(
                        "Kill Switch activation failed; rolling back rules and firewall defaults: {}",
                        err
                    );
                    if let Err(rollback) = self.restore(&policy, &rules) {
                        return Err(WindowsError::Firewall(format!(
                            "{err}; rollback: {rollback}"
                        )));
                    }
                    return Err(err);
                }

                tracing::warn!(
                    "Kill Switch enabled: all non-VPN outbound traffic is blocked by Windows Firewall"
                );
                Ok(())
            }
        })()
    }

    /// # Safety
    /// The caller keeps COM initialized on this thread for the lifetime of both interfaces.
    unsafe fn apply_rules_and_block(
        &self,
        policy: &INetFwPolicy2,
        rules: &INetFwRules,
        core_executable: Option<&Path>,
        sidecar_executable: Option<&Path>,
        server_ips: &[String],
    ) -> Result<(), WindowsError> {
        // 1. IPv4 Loopback allow (WFP inherently permits ::1 and NetFwRule rejects "::1" with 0x80070057)
        self.add_rule(
            rules,
            KS_RULE_ALLOW_LOOPBACK,
            NET_FW_ACTION_ALLOW,
            NET_FW_IP_PROTOCOL_ANY.0,
            None,
            None,
            None,
            None,
            Some("127.0.0.0/255.0.0.0"),
        )?;

        // 2. DHCP allow (UDP 67-68) so physical interface lease renewal works before/during connect
        self.add_rule(
            rules,
            KS_RULE_DHCP,
            NET_FW_ACTION_ALLOW,
            NET_FW_IP_PROTOCOL_UDP.0,
            None,
            Some("67-68"),
            Some("67-68"),
            None,
            None,
        )?;

        // 3. Target VPN Server IP(s) allow (fail closed if server IP could not be resolved so
        //    core/sidecar rules are NEVER created with unscoped RemoteAddresses)
        let valid_ips = sanitize_server_ips(server_ips);
        let core_remote_addrs = format_core_remote_addresses(&valid_ips).ok_or_else(|| {
            WindowsError::Firewall(
                "Kill Switch requires at least one resolved non-loopback VPN server IP".to_string(),
            )
        })?;
        let ips_joined = valid_ips.join(",");
        self.add_rule(
            rules,
            KS_RULE_ALLOW_SERVER,
            NET_FW_ACTION_ALLOW,
            NET_FW_IP_PROTOCOL_ANY.0,
            None,
            None,
            None,
            None,
            Some(&ips_joined),
        )?;

        // 4. Outbound traffic originating from BusterVPN_TUN local subnet (IPv4 + IPv6)
        self.add_rule(
            rules,
            KS_RULE_ALLOW_TUN,
            NET_FW_ACTION_ALLOW,
            NET_FW_IP_PROTOCOL_ANY.0,
            None,
            None,
            None,
            Some("172.19.0.0/255.255.255.252,fdfe:dcba:9876::/126"),
            None,
        )?;

        // 5. Core executable allow (sing-box.exe), strictly scoped to VPN server IP(s) + loopback
        //    so direct/ISP traffic cannot leak outside the tunnel when Kill Switch is active.
        if let Some(exe) = core_executable {
            let exe_str = exe.to_string_lossy();
            self.add_rule(
                rules,
                KS_RULE_CORE,
                NET_FW_ACTION_ALLOW,
                NET_FW_IP_PROTOCOL_ANY.0,
                Some(&exe_str),
                None,
                None,
                None,
                Some(&core_remote_addrs),
            )?;
        }

        // 6. Sidecar executable allow (xray.exe), strictly scoped to VPN server IP(s) + loopback.
        if let Some(sidecar) = sidecar_executable {
            let sidecar_str = sidecar.to_string_lossy();
            self.add_rule(
                rules,
                KS_RULE_SIDECAR,
                NET_FW_ACTION_ALLOW,
                NET_FW_IP_PROTOCOL_ANY.0,
                Some(&sidecar_str),
                None,
                None,
                None,
                Some(&core_remote_addrs),
            )?;
        }

        // 7. System DNS client allow (via svchost.exe)
        let svchost = svchost_path();
        let svchost_str = svchost.to_string_lossy();
        self.add_rule(
            rules,
            KS_RULE_DNS_UDP,
            NET_FW_ACTION_ALLOW,
            NET_FW_IP_PROTOCOL_UDP.0,
            Some(&svchost_str),
            None,
            Some("53"),
            None,
            None,
        )?;
        self.add_rule(
            rules,
            KS_RULE_DNS_TCP,
            NET_FW_ACTION_ALLOW,
            NET_FW_IP_PROTOCOL_TCP.0,
            Some(&svchost_str),
            None,
            Some("53"),
            None,
            None,
        )?;

        // 8. Fail-closed outbound block via profile DefaultOutboundAction (explicit Allow rules above take precedence;
        //    never add an explicit BLOCK-all rule because explicit Block overrides explicit Allow in Windows Firewall).
        for profile in PROFILES {
            policy
                .put_DefaultOutboundAction(*profile, NET_FW_ACTION_BLOCK)
                .map_err(|e| {
                    diagnose_firewall_error(
                        &format!("put_DefaultOutboundAction({:?}, BLOCK)", profile.0),
                        &e,
                    )
                })?;
        }

        Ok(())
    }

    /// # Safety
    /// The caller owns a valid policy in the current COM apartment.
    unsafe fn snapshot_or_reuse_journal(
        &self,
        policy: &INetFwPolicy2,
    ) -> Result<KillSwitchJournal, WindowsError> {
        if let Some(existing) = self.read_journal()? {
            return Ok(existing);
        }

        let domain_action = policy
            .get_DefaultOutboundAction(NET_FW_PROFILE2_DOMAIN)
            .map_err(|e| diagnose_firewall_error("get_DefaultOutboundAction(DOMAIN)", &e))?
            .0;
        let private_action = policy
            .get_DefaultOutboundAction(NET_FW_PROFILE2_PRIVATE)
            .map_err(|e| diagnose_firewall_error("get_DefaultOutboundAction(PRIVATE)", &e))?
            .0;
        let public_action = policy
            .get_DefaultOutboundAction(NET_FW_PROFILE2_PUBLIC)
            .map_err(|e| diagnose_firewall_error("get_DefaultOutboundAction(PUBLIC)", &e))?
            .0;

        Ok(KillSwitchJournal {
            domain_action,
            private_action,
            public_action,
            enabled_at_utc: Utc::now(),
        })
    }

    fn read_journal(&self) -> Result<Option<KillSwitchJournal>, WindowsError> {
        let bytes = match std::fs::read(&self.journal_path) {
            Ok(bytes) => bytes,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
            Err(e) => return Err(e.into()),
        };
        let saved: KillSwitchJournal = serde_json::from_slice(&bytes)
            .map_err(|e| WindowsError::Firewall(format!("Invalid Kill Switch journal: {e}")))?;
        for action in [
            saved.domain_action,
            saved.private_action,
            saved.public_action,
        ] {
            if action != NET_FW_ACTION_ALLOW.0 && action != NET_FW_ACTION_BLOCK.0 {
                return Err(WindowsError::Firewall(format!(
                    "Invalid firewall action {action}"
                )));
            }
        }
        Ok(Some(saved))
    }

    fn restore_with(
        &self,
        cleanup: Result<(), WindowsError>,
        mut apply: impl FnMut(NET_FW_PROFILE_TYPE2, NET_FW_ACTION) -> Result<(), WindowsError>,
    ) -> Result<(), WindowsError> {
        let mut errors = Vec::new();
        if let Err(e) = cleanup {
            errors.push(e.to_string());
        }
        match self.read_journal() {
            Ok(Some(saved)) => {
                let actions = [
                    saved.domain_action,
                    saved.private_action,
                    saved.public_action,
                ];
                for (&profile, action) in PROFILES.iter().zip(actions) {
                    if let Err(e) = apply(profile, NET_FW_ACTION(action)) {
                        errors.push(format!("profile {}: {e}", profile.0));
                    }
                }
                if errors.is_empty() {
                    std::fs::remove_file(&self.journal_path)?;
                }
            }
            Ok(None) => {}
            Err(e) => errors.push(format!("read Kill Switch journal: {e}")),
        }
        if errors.is_empty() {
            Ok(())
        } else {
            Err(WindowsError::Firewall(errors.join("; ")))
        }
    }

    fn restore(&self, policy: &INetFwPolicy2, rules: &INetFwRules) -> Result<(), WindowsError> {
        self.restore_with(self.cleanup_rules_internal(rules), |profile, action| {
            // SAFETY: Both calls use a live apartment-local policy and a validated profile/action.
            unsafe {
                policy.put_DefaultOutboundAction(profile, action)?;
                if policy.get_DefaultOutboundAction(profile)? != action {
                    return Err(WindowsError::Firewall("Policy readback mismatch".into()));
                }
            }
            Ok(())
        })
    }

    pub fn disable(&self) -> Result<(), WindowsError> {
        let _com = ComGuard::new()?;
        // SAFETY: Both interfaces are released on this thread before ComGuard.
        unsafe {
            let policy: INetFwPolicy2 =
                CoCreateInstance(&NetFwPolicy2, None, CLSCTX_INPROC_SERVER)?;
            let rules = policy.Rules()?;
            self.restore(&policy, &rules)
        }
    }

    pub fn cleanup_all(&self) -> Result<(), WindowsError> {
        self.disable()
    }

    pub fn recover_if_needed(&self) -> Result<bool, WindowsError> {
        // An unreadable journal still requires rule cleanup, with the read error propagated.
        if matches!(self.journal_path.try_exists(), Ok(false)) && try_present_rules()?.is_empty() {
            return Ok(false);
        }
        self.disable()?;
        Ok(true)
    }

    fn cleanup_rules_internal(&self, rules: &INetFwRules) -> Result<(), WindowsError> {
        let mut errors = Vec::new();
        for &name in KS_ALL_RULE_NAMES {
            let key = BSTR::from(name);
            for count in 0..=MAX_DUPLICATE_RULE_REMOVALS {
                // SAFETY: The caller holds the apartment and the rule name lives through both calls.
                unsafe {
                    match rules.Item(&key) {
                        Err(e) if missing_rule(&e) => break,
                        Err(e) => {
                            errors.push(format!("query {name}: {e}"));
                            break;
                        }
                        Ok(_) => {}
                    }
                    if count == MAX_DUPLICATE_RULE_REMOVALS {
                        errors.push(format!("duplicate rules remain: {name}"));
                        break;
                    }
                    if let Err(e) = rules.Remove(&key) {
                        if !missing_rule(&e) {
                            errors.push(format!("remove {name}: {e}"));
                        }
                        break;
                    }
                }
            }
        }
        if errors.is_empty() {
            Ok(())
        } else {
            Err(WindowsError::Firewall(errors.join("; ")))
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn add_rule(
        &self,
        rules: &INetFwRules,
        name: &str,
        action: NET_FW_ACTION,
        protocol: i32,
        app_name: Option<&str>,
        local_ports: Option<&str>,
        remote_ports: Option<&str>,
        local_addrs: Option<&str>,
        remote_addrs: Option<&str>,
    ) -> Result<(), WindowsError> {
        // SAFETY: The caller holds ComGuard, and COM copies each BSTR during the call.
        unsafe {
            let rule: INetFwRule = CoCreateInstance(&NetFwRule, None, CLSCTX_INPROC_SERVER)
                .map_err(|e| diagnose_firewall_error(&format!("CoCreateInstance(NetFwRule:{})", name), &e))?;

            rule.SetName(&BSTR::from(name))
                .map_err(|e| diagnose_firewall_error(&format!("SetName({})", name), &e))?;
            rule.SetDescription(&BSTR::from("Managed by BusterVPN Kill Switch"))
                .map_err(|e| diagnose_firewall_error(&format!("SetDescription({})", name), &e))?;
            rule.SetGrouping(&BSTR::from("BusterVPN"))
                .map_err(|e| diagnose_firewall_error(&format!("SetGrouping({})", name), &e))?;
            rule.SetEnabled(VARIANT_TRUE)
                .map_err(|e| diagnose_firewall_error(&format!("SetEnabled({})", name), &e))?;
            rule.SetDirection(NET_FW_RULE_DIR_OUT)
                .map_err(|e| diagnose_firewall_error(&format!("SetDirection({})", name), &e))?;
            rule.SetAction(action)
                .map_err(|e| diagnose_firewall_error(&format!("SetAction({})", name), &e))?;
            rule.SetProfiles(NET_FW_PROFILE2_ALL.0)
                .map_err(|e| diagnose_firewall_error(&format!("SetProfiles({})", name), &e))?;
            rule.SetProtocol(protocol)
                .map_err(|e| diagnose_firewall_error(&format!("SetProtocol({})", name), &e))?;

            if let Some(app) = app_name {
                rule.SetApplicationName(&BSTR::from(app))
                    .map_err(|e| diagnose_firewall_error(&format!("SetApplicationName({}, {})", name, app), &e))?;
            }
            if let Some(lp) = local_ports {
                rule.SetLocalPorts(&BSTR::from(lp))
                    .map_err(|e| diagnose_firewall_error(&format!("SetLocalPorts({}, {})", name, lp), &e))?;
            }
            if let Some(rp) = remote_ports {
                rule.SetRemotePorts(&BSTR::from(rp))
                    .map_err(|e| diagnose_firewall_error(&format!("SetRemotePorts({}, {})", name, rp), &e))?;
            }
            if let Some(la) = local_addrs {
                rule.SetLocalAddresses(&BSTR::from(la))
                    .map_err(|e| diagnose_firewall_error(&format!("SetLocalAddresses({}, {})", name, la), &e))?;
            }
            if let Some(ra) = remote_addrs {
                rule.SetRemoteAddresses(&BSTR::from(ra))
                    .map_err(|e| diagnose_firewall_error(&format!("SetRemoteAddresses({}, {})", name, ra), &e))?;
            }

            rules
                .Add(&rule)
                .map_err(|e| diagnose_firewall_error(&format!("INetFwRules::Add({})", name), &e))?;
            Ok(())
        }
    }

    fn write_journal(&self, journal: &KillSwitchJournal) -> Result<(), WindowsError> {
        if let Some(parent) = self.journal_path.parent() {
            std::fs::create_dir_all(parent)?;
        }

        let temp_path = self.journal_path.with_extension("tmp");
        let json = serde_json::to_string_pretty(journal)
            .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;

        std::fs::write(&temp_path, json)?;
        std::fs::rename(&temp_path, &self.journal_path)?;
        Ok(())
    }
}

pub fn sanitize_server_ips(server_ips: &[String]) -> Vec<String> {
    let mut seen = HashSet::new();
    let mut valid = Vec::new();
    for raw in server_ips {
        let trimmed = raw.trim();
        if let Ok(ip) = trimmed.parse::<IpAddr>() {
            if ip.is_loopback() || ip.is_unspecified() {
                continue;
            }
            let normalized = ip.to_string();
            if seen.insert(normalized.clone()) {
                valid.push(normalized);
            }
        }
    }
    valid
}

/// Builds the scoped `RemoteAddresses` string for `KS_RULE_CORE` (`sing-box.exe`) and
/// `KS_RULE_SIDECAR` (`xray.exe`): strictly the resolved VPN server IP(s) plus IPv4 loopback
/// (required for sing-box <-> xray SOCKS5 sidecar handoff), preventing any direct ISP leaks.
pub fn format_core_remote_addresses(sanitized_server_ips: &[String]) -> Option<String> {
    if sanitized_server_ips.is_empty() {
        return None;
    }
    let mut addrs = Vec::with_capacity(sanitized_server_ips.len() + 1);
    addrs.extend(sanitized_server_ips.iter().cloned());
    addrs.push("127.0.0.0/255.0.0.0".to_string());
    Some(addrs.join(","))
}

fn query_scm_service_state(service_name: &str) -> String {
    use windows::Win32::System::Services::{
        CloseServiceHandle, OpenSCManagerW, OpenServiceW, QueryServiceStatus,
        SC_MANAGER_CONNECT, SERVICE_QUERY_STATUS, SERVICE_RUNNING, SERVICE_START_PENDING,
        SERVICE_STATUS, SERVICE_STOPPED, SERVICE_STOP_PENDING,
    };

    // SAFETY: The name is NUL terminated, status is writable, and both handles are closed.
    unsafe {
        let Ok(scm) = OpenSCManagerW(None, None, SC_MANAGER_CONNECT) else {
            return "Unavailable".to_string();
        };
        if scm.is_invalid() {
            return "Unavailable".to_string();
        }

        let name_w: Vec<u16> = service_name.encode_utf16().chain(std::iter::once(0)).collect();
        let svc = match OpenServiceW(scm, PCWSTR(name_w.as_ptr()), SERVICE_QUERY_STATUS) {
            Ok(h) if !h.is_invalid() => h,
            _ => {
                let _ = CloseServiceHandle(scm);
                return "NotInstalled".to_string();
            }
        };

        let mut status = SERVICE_STATUS::default();
        let res = QueryServiceStatus(svc, &mut status);
        let _ = CloseServiceHandle(svc);
        let _ = CloseServiceHandle(scm);

        if res.is_err() {
            return "Unknown".to_string();
        }

        match status.dwCurrentState {
            SERVICE_RUNNING => "Running".to_string(),
            SERVICE_STOPPED => "Stopped".to_string(),
            SERVICE_START_PENDING => "StartPending".to_string(),
            SERVICE_STOP_PENDING => "StopPending".to_string(),
            other => format!("State({})", other.0),
        }
    }
}

pub fn format_firewall_hresult_diagnostic(
    step: &str,
    hr: u32,
    win32_msg: &str,
    bfe_state: &str,
    mpssvc_state: &str,
    elevated: bool,
) -> String {
    let hint = match hr {
        0x80070005 => "Access denied (E_ACCESSDENIED): run BusterVPN or BusterVPNService with Administrator/SYSTEM privileges.",
        0x800706D9 | 0x80070426 | 0x80070422 => {
            "Windows Defender Firewall (mpssvc) or Base Filtering Engine (BFE) is stopped/disabled or overridden by third-party security software."
        }
        0x80070057 => "Invalid Windows Firewall rule parameter (E_INVALIDARG).",
        0x80040154 => "Windows Firewall COM policy class is not registered (REGDB_E_CLASSNOTREG).",
        _ if bfe_state != "Running" || mpssvc_state != "Running" => {
            "Windows Firewall service dependency (BFE/mpssvc) is not running."
        }
        _ if !elevated => "Process is not elevated; administrative privileges are required.",
        _ => "Check Windows Defender Firewall status and third-party antivirus/firewall overrides.",
    };

    format!(
        "{} failed with HRESULT 0x{:08X} ({}) [elevated={}, BFE={}, mpssvc={}]. {}",
        step,
        hr,
        win32_msg.trim(),
        elevated,
        bfe_state,
        mpssvc_state,
        hint
    )
}

fn diagnose_firewall_error(step: &str, err: &windows::core::Error) -> WindowsError {
    let hr = err.code().0 as u32;
    let bfe_state = query_scm_service_state("BFE");
    let mpssvc_state = query_scm_service_state("mpssvc");
    let elevated = is_elevated();
    let msg = format_firewall_hresult_diagnostic(
        step,
        hr,
        &err.message(),
        &bfe_state,
        &mpssvc_state,
        elevated,
    );
    tracing::error!("Windows Firewall Kill Switch error: {}", msg);
    WindowsError::Firewall(msg)
}

fn svchost_path() -> PathBuf {
    let sys_root = std::env::var("SystemRoot").unwrap_or_else(|_| "C:\\Windows".to_string());
    PathBuf::from(sys_root).join("System32").join("svchost.exe")
}

/// RAII Guard for COM initialization on the current thread.
struct ComGuard {
    should_uninit: bool,
}

impl ComGuard {
    fn new() -> Result<Self, WindowsError> {
        // SAFETY: COM is initialized on the calling thread and balanced in Drop on success.
        unsafe {
            let hr = CoInitializeEx(None, COINIT_MULTITHREADED);
            if hr == S_OK || hr == S_FALSE {
                Ok(Self {
                    should_uninit: true,
                })
            } else if hr == RPC_E_CHANGED_MODE {
                // Thread is already initialized as STA (e.g., Tauri/WebView2 thread);
                // COM calls work on this thread and must NOT be balanced with CoUninitialize().
                Ok(Self {
                    should_uninit: false,
                })
            } else {
                let err = windows::core::Error::from(hr);
                Err(diagnose_firewall_error("CoInitializeEx(COINIT_MULTITHREADED)", &err))
            }
        }
    }
}

impl Drop for ComGuard {
    fn drop(&mut self) {
        if self.should_uninit {
            // SAFETY: Only a successful CoInitializeEx needs the matching uninitialize.
            unsafe {
                CoUninitialize();
            }
        }
    }
}

/// Returns any `BusterVPN_KS_*` Windows Firewall rules currently present.
fn missing_rule(error: &windows::core::Error) -> bool {
    use windows::Win32::Foundation::{ERROR_FILE_NOT_FOUND, ERROR_NOT_FOUND};
    [ERROR_FILE_NOT_FOUND, ERROR_NOT_FOUND]
        .iter()
        .any(|code| error.code() == code.to_hresult())
}

fn try_present_rules() -> Result<Vec<String>, WindowsError> {
    let _com = ComGuard::new()?;
    let mut found = Vec::new();
    // SAFETY: All firewall interfaces stay on this apartment and drop before ComGuard.
    unsafe {
        let policy: INetFwPolicy2 = CoCreateInstance(&NetFwPolicy2, None, CLSCTX_INPROC_SERVER)?;
        let rules = policy.Rules()?;
        for &name in KS_ALL_RULE_NAMES {
            match rules.Item(&BSTR::from(name)) {
                Ok(_) => found.push(name.to_string()),
                Err(e) if missing_rule(&e) => {}
                Err(e) => return Err(e.into()),
            }
        }
    }
    Ok(found)
}

pub fn list_present_kill_switch_rules() -> Vec<String> {
    try_present_rules().unwrap_or_else(|e| {
        tracing::warn!("Unable to list Kill Switch rules: {e}");
        Vec::new()
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use windows::Win32::System::Com::COINIT_APARTMENTTHREADED;

    #[test]
    fn only_confirmed_restoration_consumes_a_valid_journal() {
        let path = std::env::temp_dir().join(format!("ks-test-{}.json", std::process::id()));
        let ks = FirewallKillSwitch::new(&path);
        std::fs::write(&path, b"broken").unwrap();
        assert!(ks
            .restore_with(Ok(()), |_, _| panic!("invalid journal"))
            .is_err());
        assert!(path.exists());
        let mut saved = KillSwitchJournal {
            domain_action: NET_FW_ACTION_BLOCK.0,
            private_action: NET_FW_ACTION_ALLOW.0,
            public_action: -1,
            enabled_at_utc: Utc::now(),
        };
        ks.write_journal(&saved).unwrap();
        assert!(ks
            .restore_with(Ok(()), |_, _| panic!("invalid action"))
            .is_err());
        saved.public_action = NET_FW_ACTION_BLOCK.0;
        ks.write_journal(&saved).unwrap();
        let mut calls = 0;
        assert!(ks
            .restore_with(Ok(()), |_, _| {
                calls += 1;
                Err(WindowsError::Firewall("readback".into()))
            })
            .is_err());
        assert_eq!(calls, 3);
        assert!(path.exists());
        let failure = Err(WindowsError::Firewall("rules busy".into()));
        assert!(ks.restore_with(failure, |_, _| Ok(())).is_err());
        assert!(path.exists());
        let mut actions = Vec::new();
        ks.restore_with(Ok(()), |_, a| {
            actions.push(a.0);
            Ok(())
        })
        .unwrap();
        assert_eq!(
            actions,
            [
                saved.domain_action,
                saved.private_action,
                saved.public_action
            ]
        );
        assert!(!path.exists());
        ks.restore_with(Ok(()), |_, _| panic!("missing journal"))
            .unwrap();
    }

    #[test]
    fn test_firewall_rule_constants() {
        assert_eq!(KS_ALL_RULE_NAMES.len(), 11);
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_AllowLoopback"));
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_AllowServer"));
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_AllowTun"));
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_BlockAll"));
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_Loopback"));
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_Core"));
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_Sidecar"));
        assert!(KS_ALL_RULE_NAMES.contains(&"BusterVPN_KS_Server"));
    }

    #[test]
    fn test_com_guard_on_sta_and_mta_threads() {
        // SAFETY: This test balances STA initialization and cleanup on a dedicated thread.
        let sta_handle = std::thread::spawn(|| unsafe {
            let sta_hr = CoInitializeEx(None, COINIT_APARTMENTTHREADED);
            assert!(sta_hr == S_OK || sta_hr == S_FALSE);

            let guard = ComGuard::new().expect("ComGuard must succeed on STA thread");
            assert!(!guard.should_uninit, "STA thread must not call CoUninitialize from ComGuard");
            drop(guard);

            CoUninitialize();
        });
        sta_handle.join().expect("STA thread panicked");

        let mta_handle = std::thread::spawn(|| {
            let guard = ComGuard::new().expect("ComGuard must succeed on fresh MTA thread");
            assert!(guard.should_uninit, "Fresh MTA thread must uninitialize COM on drop");
            drop(guard);
        });
        mta_handle.join().expect("MTA thread panicked");
    }

    #[test]
    fn test_sanitize_server_ips() {
        let input = vec![
            "127.0.0.1".to_string(),
            "::1".to_string(),
            "0.0.0.0".to_string(),
            " 1.1.1.1 ".to_string(),
            "1.1.1.1".to_string(),
            "not-an-ip".to_string(),
            "2001:db8::1".to_string(),
        ];
        assert_eq!(
            sanitize_server_ips(&input),
            vec!["1.1.1.1".to_string(), "2001:db8::1".to_string()]
        );
        assert_eq!(
            format_core_remote_addresses(&["203.0.113.10".to_string()]),
            Some("203.0.113.10,127.0.0.0/255.0.0.0".to_string())
        );
        assert_eq!(format_core_remote_addresses(&[]), None);
    }

    #[test]
    fn test_firewall_diagnostic_messages() {
        let denied = format_firewall_hresult_diagnostic(
            "put_DefaultOutboundAction",
            0x80070005,
            "Access is denied.",
            "Running",
            "Running",
            false,
        );
        assert!(denied.contains("0x80070005"));
        assert!(denied.contains("E_ACCESSDENIED"));
        assert!(denied.contains("BFE=Running"));
        assert!(denied.contains("mpssvc=Running"));

        let svc_stopped = format_firewall_hresult_diagnostic(
            "INetFwPolicy2::Rules",
            0x800706D9,
            "There are no more endpoints available from the endpoint mapper.",
            "Running",
            "Stopped",
            true,
        );
        assert!(svc_stopped.contains("0x800706D9"));
        assert!(svc_stopped.contains("mpssvc=Stopped"));
        assert!(svc_stopped.contains("BFE"));

        let invalid_arg = format_firewall_hresult_diagnostic(
            "SetRemoteAddresses",
            0x80070057,
            "The parameter is incorrect.",
            "Running",
            "Running",
            true,
        );
        assert!(invalid_arg.contains("0x80070057"));
        assert!(invalid_arg.contains("E_INVALIDARG"));
    }
}
