//! Network routing, physical gateway discovery, and TUN bypass route management.
//!
//! Provides utilities to:
//! - Check process administrator elevation (required for TUN/Wintun & route modification).
//! - Discover the physical default gateway via `route print -4` or IP Helper table.
//! - Add/remove host bypass routes (`route ADD <ip> MASK 255.255.255.255 <gateway> METRIC 1`)
//!   to prevent encrypted VPN core transport from routing into the TUN adapter (DNS/transport loop).
//! - Apply static DNS resolvers to the TUN interface via `netsh.exe`.

use std::net::{IpAddr, Ipv4Addr, ToSocketAddrs};
use std::path::Path;
use std::process::Command;
use std::os::windows::process::CommandExt;
use windows::Win32::NetworkManagement::IpHelper::{
    DeleteIpForwardEntry2, FreeMibTable, GetIfTable2, GetIpForwardTable2, MIB_IF_ROW2,
    MIB_IPFORWARD_ROW2,
};
use crate::error::WindowsError;

const CREATE_NO_WINDOW: u32 = 0x08000000;

#[derive(Debug, Clone)]
pub struct TunBypassRoute {
    pub server_addresses: Vec<String>,
    pub added_addresses: Vec<String>,
    pub physical_gateway: String,
    pub physical_interface_name: Option<String>,
    pub physical_local_address: Option<String>,
}

/// Checks if the current process is running with administrative privileges (elevated token).
pub fn is_elevated() -> bool {
    use windows::Win32::Foundation::CloseHandle;
    use windows::Win32::Security::{GetTokenInformation, TokenElevation, TOKEN_ELEVATION, TOKEN_QUERY};
    use windows::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};

    // SAFETY: TokenElevation writes into a correctly sized buffer, and we close the token once.
    unsafe {
        let mut token = windows::Win32::Foundation::HANDLE::default();
        if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token).is_err() {
            return false;
        }

        let mut elevation = TOKEN_ELEVATION::default();
        let mut return_length = 0u32;
        let success = GetTokenInformation(
            token,
            TokenElevation,
            Some(&mut elevation as *mut _ as *mut _),
            std::mem::size_of::<TOKEN_ELEVATION>() as u32,
            &mut return_length,
        );

        let _ = CloseHandle(token);

        success.is_ok() && elevation.TokenIsElevated != 0
    }
}

/// Resolves a server host name (or IP string) to distinct IPv4 addresses.
pub fn resolve_server_ipv4(server_host: &str) -> Result<Vec<String>, WindowsError> {
    let host = server_host.trim().trim_matches('[').trim_matches(']');
    if let Ok(ip) = host.parse::<Ipv4Addr>() {
        return Ok(vec![ip.to_string()]);
    }

    // Flush DNS cache immediately before resolving so stale entries are never pinned into /32 bypass routes.
    if let Err(e) = flush_dns_cache() {
        tracing::warn!("DNS cache flush before resolution failed: {e}");
    }

    // Try resolving host:443 to get socket addresses
    let socket_str = format!("{}:443", host);
    if let Ok(addrs) = socket_str.to_socket_addrs() {
        let mut ips = Vec::new();
        for addr in addrs {
            if let IpAddr::V4(v4) = addr.ip() {
                let s = v4.to_string();
                if !ips.contains(&s) {
                    ips.push(s);
                }
            }
        }
        if !ips.is_empty() {
            return Ok(ips);
        }
    }

    Err(WindowsError::ProcessStart(format!(
        "Failed to resolve server hostname '{}' to any IPv4 address",
        server_host
    )))
}

/// Discovers the physical default gateway by parsing `route PRINT -4`.
pub fn find_physical_gateway() -> Result<String, WindowsError> {
    let output = Command::new("route")
        .args(["PRINT", "-4"])
        .creation_flags(CREATE_NO_WINDOW)
        .output()
        .map_err(|e| WindowsError::ProcessStart(format!("Failed to execute 'route PRINT -4': {}", e)))?;

    if !output.status.success() {
        return Err(WindowsError::ProcessStart(
            "route PRINT command returned non-zero exit code".to_string(),
        ));
    }

    let text = String::from_utf8_lossy(&output.stdout);
    parse_default_gateway(&text).ok_or_else(|| {
        WindowsError::ProcessStart("No physical IPv4 default gateway found in routing table".to_string())
    })
}

/// Parses the default IPv4 gateway (`0.0.0.0` mask `0.0.0.0`) from `route PRINT -4` output.
pub fn parse_default_gateway(route_output: &str) -> Option<String> {
    // Looking for lines like:
    // Network Destination        Netmask          Gateway       Interface  Metric
    //           0.0.0.0          0.0.0.0      192.168.1.1    192.168.1.50      25
    let mut best_gateway = None;
    let mut lowest_metric = u32::MAX;

    for line in route_output.lines() {
        let tokens: Vec<&str> = line.split_whitespace().collect();
        if tokens.len() >= 5
            && tokens[0] == "0.0.0.0"
            && tokens[1] == "0.0.0.0"
        {
            let gateway = tokens[2];
            let metric: u32 = tokens.last().and_then(|m| m.parse().ok()).unwrap_or(u32::MAX);

            // Filter out non-routable gateways or loopback
            if gateway != "On-link"
                && gateway != "127.0.0.1"
                && gateway != "0.0.0.0"
                && metric < lowest_metric
            {
                lowest_metric = metric;
                best_gateway = Some(gateway.to_string());
            }
        }
    }

    best_gateway
}

/// Installs host bypass routes for the VPN server IP(s) via the physical gateway.
/// This prevents core connection packets from being caught in the TUN default route.
pub fn add_server_bypass_route(
    server_host: &str,
    physical_gateway: Option<&str>,
) -> Result<TunBypassRoute, WindowsError> {
    let addresses = resolve_server_ipv4(server_host)?;
    let gateway = match physical_gateway {
        Some(gw) => gw.to_string(),
        None => find_physical_gateway()?,
    };

    let mut added = Vec::new();

    for addr in &addresses {
        let add_out = Command::new("route")
            .args(["ADD", addr, "MASK", "255.255.255.255", &gateway, "METRIC", "1"])
            .creation_flags(CREATE_NO_WINDOW)
            .output();

        match add_out {
            Ok(output) if output.status.success() => {
                added.push(addr.clone());
            }
            Ok(output) => {
                let err_text = format!("{} {}", String::from_utf8_lossy(&output.stderr), String::from_utf8_lossy(&output.stdout));
                if err_text.contains("already exists") || err_text.contains("уже существует") {
                    // Try to CHANGE the existing route
                    let change_out = Command::new("route")
                        .args(["CHANGE", addr, "MASK", "255.255.255.255", &gateway, "METRIC", "1"])
                        .creation_flags(CREATE_NO_WINDOW)
                        .output();

                    if let Ok(c_out) = change_out {
                        if c_out.status.success() {
                            added.push(addr.clone());
                            continue;
                        }
                    }
                }
                tracing::warn!("Could not add bypass route for {}: {}", addr, err_text);
            }
            Err(e) => {
                tracing::warn!("Failed to execute route ADD for {}: {}", addr, e);
            }
        }
    }

    tracing::info!("VPN server bypass routes installed via {}: {:?}", gateway, added);

    Ok(TunBypassRoute {
        server_addresses: addresses,
        added_addresses: added,
        physical_gateway: gateway,
        physical_interface_name: None,
        physical_local_address: None,
    })
}

/// Removes all host bypass routes previously installed by BusterVPN.
pub fn remove_server_bypass_route(route: &TunBypassRoute) -> Result<(), WindowsError> {
    use windows::Win32::Networking::WinSock::{AF_INET, SOCKADDR_INET};
    fn ipv4(address: &SOCKADDR_INET) -> Option<String> {
        // SAFETY: The family tag identifies which member of SOCKADDR_INET is initialized.
        unsafe {
            (address.si_family == AF_INET).then(|| {
                Ipv4Addr::from(address.Ipv4.sin_addr.S_un.S_addr.to_ne_bytes()).to_string()
            })
        }
    }
    remove_routes(|row| {
        row.DestinationPrefix.PrefixLength == 32
            && ipv4(&row.DestinationPrefix.Prefix)
                .is_some_and(|ip| route.added_addresses.contains(&ip))
            && ipv4(&row.NextHop).as_ref() == Some(&route.physical_gateway)
    })
}

/// Applies static DNS servers to a network interface using `netsh.exe`.
pub fn apply_dns_servers(interface_name: &str, dns_servers: &[String]) -> Result<bool, WindowsError> {
    let ipv4_dns: Vec<&String> = dns_servers
        .iter()
        .filter(|ip| ip.parse::<Ipv4Addr>().is_ok())
        .collect();

    if ipv4_dns.is_empty() {
        return Ok(false);
    }

    // Set primary DNS: netsh interface ip set dns name="<interface>" static <primary> validate=no
    let primary = ipv4_dns[0];
    let output = Command::new("netsh")
        .args([
            "interface",
            "ip",
            "set",
            "dns",
            &format!("name={}", interface_name),
            "static",
            primary,
            "validate=no",
        ])
        .creation_flags(CREATE_NO_WINDOW)
        .output()
        .map_err(|e| WindowsError::ProcessStart(format!("Failed to run netsh primary DNS: {}", e)))?;

    if !output.status.success() {
        let err = format!("{} {}", String::from_utf8_lossy(&output.stderr), String::from_utf8_lossy(&output.stdout));
        tracing::warn!("Failed to set primary DNS on {}: {}", interface_name, err);
        return Ok(false);
    }

    // Add secondary DNS servers: netsh interface ip add dns name="<interface>" <sec> index=<idx> validate=no
    for (idx, sec) in ipv4_dns.iter().skip(1).enumerate() {
        let _ = Command::new("netsh")
            .args([
                "interface",
                "ip",
                "add",
                "dns",
                &format!("name={}", interface_name),
                sec,
                &format!("index={}", idx + 2),
                "validate=no",
            ])
            .creation_flags(CREATE_NO_WINDOW)
            .output();
    }

    tracing::info!("Applied DNS servers to {}: {:?}", interface_name, ipv4_dns);
    Ok(true)
}

struct MibTable(*const std::ffi::c_void);

impl Drop for MibTable {
    fn drop(&mut self) {
        // SAFETY: Constructed only from successful IP Helper table allocations.
        unsafe { FreeMibTable(self.0) };
    }
}

fn with_interfaces<T>(read: impl FnOnce(&[MIB_IF_ROW2]) -> T) -> Result<T, WindowsError> {
    let mut table = std::ptr::null_mut();
    // SAFETY: The out pointer is writable. On success the guard owns the allocation.
    unsafe { GetIfTable2(&mut table) }.ok()?;
    let _owner = MibTable(table.cast());
    // SAFETY: The successful snapshot contains NumEntries contiguous rows. The
    // slice cannot escape the callback and remains valid until _owner drops.
    let rows = unsafe {
        std::slice::from_raw_parts(
            std::ptr::addr_of!((*table).Table).cast::<MIB_IF_ROW2>(),
            (*table).NumEntries as usize,
        )
    };
    Ok(read(rows))
}

fn is_detached(
    status: windows::Win32::NetworkManagement::Ndis::IF_OPER_STATUS,
    bindings: [windows::Win32::Foundation::WIN32_ERROR; 2],
) -> bool {
    use windows::Win32::Foundation::ERROR_NOT_FOUND;
    use windows::Win32::NetworkManagement::Ndis::{IfOperStatusDown, IfOperStatusNotPresent};
    (status == IfOperStatusDown || status == IfOperStatusNotPresent) && bindings == [ERROR_NOT_FOUND; 2]
}

fn detached_wintun(row: &MIB_IF_ROW2) -> bool {
    use windows::Win32::NetworkManagement::IpHelper::{GetIpInterfaceEntry, MIB_IPINTERFACE_ROW};
    use windows::Win32::Networking::WinSock::{AF_INET, AF_INET6};

    // GetIfTable2 can retain a Wintun row long after netsh lost both IP interfaces.
    let bindings = [AF_INET, AF_INET6].map(|family| {
        let mut ip = MIB_IPINTERFACE_ROW {
            Family: family,
            InterfaceIndex: row.InterfaceIndex,
            ..Default::default()
        };
        // SAFETY: ip is an initialized, writable row with the requested family and interface index.
        unsafe { GetIpInterfaceEntry(&mut ip) }
    });
    is_detached(row.OperStatus, bindings)
}

fn tun_interfaces() -> Result<Vec<(u32, String)>, WindowsError> {
    with_interfaces(|rows| {
        rows.iter()
            .filter_map(|row| {
                let len = row.Alias.iter().position(|&c| c == 0)?;
                let alias = String::from_utf16_lossy(&row.Alias[..len]);
                ((alias == "BusterVPN_TUN" || alias == "BusterVPN") && !detached_wintun(row))
                    .then_some((row.InterfaceIndex, alias))
            })
            .collect()
    })
}

fn active_tun_octets(rows: &[MIB_IF_ROW2]) -> Option<(u64, u64)> {
    use windows::Win32::NetworkManagement::Ndis::IfOperStatusUp;
    rows.iter()
        .find(|row| {
            row.OperStatus == IfOperStatusUp
                && row.Alias.iter().copied().take_while(|&c| c != 0)
                    .eq("BusterVPN_TUN".encode_utf16())
        })
        .map(|row| (row.InOctets, row.OutOctets))
}

/// Snapshot of the active tunnel's receive and transmit octets, in that order.
pub fn tun_octets() -> Option<(u64, u64)> {
    with_interfaces(active_tun_octets).ok().flatten()
}

fn remove_routes(matches: impl Fn(&MIB_IPFORWARD_ROW2) -> bool) -> Result<(), WindowsError> {
    use windows::Win32::Foundation::ERROR_NOT_FOUND;
    use windows::Win32::Networking::WinSock::AF_UNSPEC;
    let mut table = std::ptr::null_mut();
    let mut errors = Vec::new();
    // SAFETY: The snapshot remains owned throughout iteration. Deletion affects the OS table
    // and does not invalidate the snapshot returned by GetIpForwardTable2.
    unsafe {
        GetIpForwardTable2(AF_UNSPEC, &mut table).ok()?;
        let _owner = MibTable(table.cast());
        let rows = std::slice::from_raw_parts(
            std::ptr::addr_of!((*table).Table).cast::<MIB_IPFORWARD_ROW2>(),
            (*table).NumEntries as usize,
        );
        for row in rows.iter().filter(|row| matches(row)) {
            let status = DeleteIpForwardEntry2(row);
            if status != ERROR_NOT_FOUND {
                if let Err(e) = status.ok() {
                    errors.push(format!(
                        "Delete route on interface {}: {e}",
                        row.InterfaceIndex
                    ));
                }
            }
        }
    }
    cleanup_result(errors)
}

fn cleanup_result(errors: Vec<String>) -> Result<(), WindowsError> {
    if errors.is_empty() {
        Ok(())
    } else {
        Err(std::io::Error::other(errors.join("; ")).into())
    }
}

pub fn remove_virtual_tun_routes() -> Result<(), WindowsError> {
    let interfaces = tun_interfaces()?;
    remove_routes(|row| {
        row.DestinationPrefix.PrefixLength == 1
            && interfaces
                .iter()
                .any(|(index, _)| *index == row.InterfaceIndex)
    })
}

/// Flushes the Windows DNS resolver cache to clear stale tunnel DNS entries.
pub fn flush_dns_cache() -> Result<(), WindowsError> {
    use windows::core::s;
    use windows::core::PCWSTR;
    use windows::Win32::Foundation::FreeLibrary;
    use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryW};

    let mut flushed_api = false;
    let wide_dns: Vec<u16> = "dnsapi.dll".encode_utf16().chain(std::iter::once(0)).collect();
    // SAFETY: The export has the DNSAPI BOOL(void) ABI and is invoked before unloading.
    unsafe {
        if let Ok(module) = LoadLibraryW(PCWSTR(wide_dns.as_ptr())) {
            if let Some(proc) = GetProcAddress(module, s!("DnsFlushResolverCache")) {
                type DnsFlushFn = unsafe extern "system" fn() -> i32;
                let flush_fn: DnsFlushFn = std::mem::transmute(proc);
                flushed_api = flush_fn() != 0;
            }
            let _ = FreeLibrary(module);
        }
    }

    if !flushed_api {
        checked_command("ipconfig", &["/flushdns"])?;
    }
    Ok(())
}

fn checked_command(exe: &str, args: &[&str]) -> Result<std::process::Output, WindowsError> {
    let output = Command::new(exe)
        .args(args)
        .creation_flags(CREATE_NO_WINDOW)
        .output()
        .map_err(|e| std::io::Error::new(e.kind(), format!("{exe} {args:?}: {e}")))?;
    if !output.status.success() {
        return Err(std::io::Error::other(format!(
            "{exe} {args:?}: {} {}",
            output.status,
            String::from_utf8_lossy(&output.stderr).trim()
        ))
        .into());
    }
    Ok(output)
}

/// The owning process releases its Wintun handles on exit. Clean only residual interfaces.
/// Opening another Wintun handle here cannot release a handle owned by a different process.
pub fn dismantle_wintun_adapter(_wintun_dll_path: Option<&Path>) -> Result<(), WindowsError> {
    let mut errors = Vec::new();
    if let Err(e) = remove_virtual_tun_routes() {
        errors.push(format!("TUN routes: {e}"));
    }
    match tun_interfaces() {
        Ok(interfaces) => {
            for (_, alias) in interfaces {
                let name = format!("name={alias}");
                for args in [
                    &["interface", "ip", "delete", "dns", &name, "all"][..],
                    &["interface", "set", "interface", &name, "admin=disable"][..],
                ] {
                    if let Err(e) = checked_command("netsh", args) {
                        // The core can remove the adapter between enumeration and netsh.
                        if !tun_interfaces().is_ok_and(|rows| rows.iter().all(|(_, a)| a != &alias))
                        {
                            errors.push(e.to_string());
                        }
                    }
                }
            }
        }
        Err(e) => errors.push(format!("Enumerate TUN: {e}")),
    }
    if let Err(e) = cleanup_orphaned_pnp_adapters() {
        errors.push(format!("PnP: {e}"));
    }
    if let Err(e) = flush_dns_cache() {
        errors.push(format!("DNS cache: {e}"));
    }
    cleanup_result(errors)
}

fn cleanup_orphaned_pnp_adapters() -> Result<(), WindowsError> {
    let output = checked_command("pnputil", &["/enum-devices", "/class", "Net"])?;
    let mut errors = Vec::new();
    let text = String::from_utf8_lossy(&output.stdout);
    let mut instance = None;
    for line in text.lines().map(str::trim) {
        if line.is_empty() {
            instance = None;
        } else if let Some(pos) = line.to_ascii_uppercase().find("SWD\\WINTUN\\") {
            instance = Some(&line[pos..]);
        } else if line.to_ascii_lowercase().contains("bustervpn") {
            if let Some(id) = instance.take() {
                if let Err(e) = checked_command("pnputil", &["/remove-device", id]) {
                    errors.push(e.to_string());
                }
            }
        }
    }
    cleanup_result(errors)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_active_exact_tun_alias_supplies_octets() {
        use windows::Win32::NetworkManagement::Ndis::{IfOperStatusDown, IfOperStatusUp};
        let row = |name: &str, status| {
            let mut row = MIB_IF_ROW2 {
                OperStatus: status,
                InOctets: 200,
                OutOctets: 100,
                ..Default::default()
            };
            for (dst, src) in row.Alias.iter_mut().zip(name.encode_utf16()) {
                *dst = src;
            }
            row
        };
        assert_eq!(active_tun_octets(&[]), None);
        assert_eq!(active_tun_octets(&[
            row("BusterVPN_TUN", IfOperStatusDown),
            row("BusterVPN_TUN2", IfOperStatusUp),
            row("BusterVPN", IfOperStatusUp),
        ]), None);
        assert_eq!(active_tun_octets(&[row("BusterVPN_TUN", IfOperStatusUp)]), Some((200, 100)));
        with_interfaces(|rows| assert!(!rows.is_empty())).unwrap();
    }

    #[test]
    fn only_unbound_down_interfaces_are_stale() {
        use windows::Win32::Foundation::{ERROR_ACCESS_DENIED, ERROR_NOT_FOUND, NO_ERROR};
        use windows::Win32::NetworkManagement::Ndis::{IfOperStatusDown, IfOperStatusUp};
        let absent = [ERROR_NOT_FOUND; 2];
        assert!(is_detached(IfOperStatusDown, absent));
        assert!(!is_detached(IfOperStatusUp, absent));
        for result in [NO_ERROR, ERROR_ACCESS_DENIED] {
            assert!(!is_detached(IfOperStatusDown, [ERROR_NOT_FOUND, result]));
            assert!(!is_detached(IfOperStatusDown, [result, ERROR_NOT_FOUND]));
        }
    }

    #[test]
    fn test_parse_default_gateway() {
        let sample_output = r#"
===========================================================================
Interface List
 10...00 15 5d 12 34 56 ......Hyper-V Virtual Ethernet Adapter
  1...........................Software Loopback Interface 1
===========================================================================

IPv4 Route Table
===========================================================================
Active Routes:
Network Destination        Netmask          Gateway       Interface  Metric
          0.0.0.0          0.0.0.0      192.168.1.1     192.168.1.42     15
        127.0.0.0        255.0.0.0         On-link         127.0.0.1    331
      192.168.1.0    255.255.255.0         On-link      192.168.1.42    271
===========================================================================
"#;
        let gw = parse_default_gateway(sample_output);
        assert_eq!(gw, Some("192.168.1.1".to_string()));
    }

    #[test]
    fn test_dismantle_wintun_adapter_graceful() {
        let res = dismantle_wintun_adapter(None);
        assert!(res.is_ok());
    }

    #[test]
    fn test_remove_virtual_tun_routes() {
        remove_virtual_tun_routes().unwrap();
    }

    #[test]
    fn test_flush_dns_cache() {
        flush_dns_cache().unwrap();
    }
}
