use crate::models::DnsPreset;
use serde_json::{json, Value};
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};

#[derive(Debug)]
pub struct ResolvedDns {
    pub(crate) remote: Value,
    pub adapter: Vec<String>,
}

fn udp(ip: IpAddr) -> Value {
    json!({"tag":"remote","type":"udp","server":ip,"detour":"proxy"})
}

fn custom_server(raw: &str) -> Result<Value, &'static str> {
    const INVALID: &str = "Expected an IP literal or an IP-based https:// or tls:// DNS URL";
    if let Ok(ip) = raw.parse::<IpAddr>() {
        return Ok(udp(ip));
    }
    if raw.chars().any(|c| c.is_whitespace() || c.is_control())
        || raw.contains(['\\', '?', '#', '@'])
    {
        return Err(INVALID);
    }
    let (scheme, rest) = raw.split_once("://").ok_or(INVALID)?;
    let transport = match scheme.to_ascii_lowercase().as_str() {
        "https" => "https",
        "tls" | "dot" => "tls",
        _ => return Err(INVALID),
    };
    // Validate the original authority before URL normalization can turn abbreviated
    // or numeric host names into seemingly valid IPv4 addresses.
    let authority = rest.split('/').next().ok_or(INVALID)?;
    let (ip, port) = if let Ok(addr) = authority.parse::<SocketAddr>() {
        if addr.port() == 0 || authority.contains('%') {
            return Err(INVALID);
        }
        (addr.ip(), Some(addr.port()))
    } else if let Some(host) = authority
        .strip_prefix('[')
        .and_then(|h| h.strip_suffix(']'))
    {
        (
            IpAddr::V6(host.parse::<Ipv6Addr>().map_err(|_| INVALID)?),
            None,
        )
    } else {
        (
            IpAddr::V4(authority.parse::<Ipv4Addr>().map_err(|_| INVALID)?),
            None,
        )
    };
    let path = &rest[authority.len()..];
    let mut server = json!({"tag":"remote","type":transport,"server":ip,"detour":"proxy"});
    if let Some(port) = port {
        server["server_port"] = json!(port);
    }
    if transport == "https" {
        let url = url::Url::parse(raw).map_err(|_| INVALID)?;
        if url.path() != path && !path.is_empty() || path.contains('%') || path.contains("//") {
            return Err(INVALID);
        }
        server["path"] = json!(if path.is_empty() { "/dns-query" } else { path });
    } else if !matches!(path, "" | "/") {
        return Err("DNS over TLS does not accept a URL path");
    }
    Ok(server)
}

/// sing-box uses one remote resolver. Windows receives only standalone IPv4
/// addresses, never an encrypted endpoint repurposed as a plaintext resolver.
pub fn resolve_dns(preset: DnsPreset, custom: &[String]) -> Result<ResolvedDns, String> {
    let fallback = || vec!["1.1.1.1".to_owned(), "8.8.8.8".to_owned()];
    let adapter = match preset {
        DnsPreset::Default => fallback(),
        DnsPreset::Cloudflare => vec!["1.1.1.1".into(), "1.0.0.1".into()],
        DnsPreset::Quad9 => vec!["9.9.9.9".into(), "149.112.112.112".into()],
        DnsPreset::AdGuard => vec!["94.140.14.14".into(), "94.140.15.15".into()],
        DnsPreset::Custom => {
            let mut first = None;
            let mut adapter = Vec::new();
            for (index, raw) in custom.iter().enumerate() {
                let server = custom_server(raw)
                    .map_err(|e| format!("Invalid custom DNS server #{}: {e}", index + 1))?;
                first.get_or_insert(server);
                if raw.parse::<Ipv4Addr>().is_ok() && !adapter.contains(raw) {
                    adapter.push(raw.clone());
                }
            }
            return Ok(ResolvedDns {
                remote: first.ok_or("Custom DNS requires at least one resolver")?,
                adapter: if adapter.is_empty() {
                    fallback()
                } else {
                    adapter
                },
            });
        }
    };
    Ok(ResolvedDns {
        remote: udp(adapter[0].parse().map_err(|_| "Invalid preset IP")?),
        adapter,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn rejects_invalid_custom_entries_including_secondary() {
        assert!(resolve_dns(DnsPreset::Custom, &[]).is_err());
        for bad in [
            "",
            "  ",
            "localhost",
            "https://dns.example.org/dns-query",
            "https://127.1",
            "http://1.1.1.1",
            "https://user@1.1.1.1",
            "tls://9.9.9.9:0",
            "tls://[::1]/query",
            "1.2.3.4:53",
            "https://1.2.3.4/path#bad",
            "tls://9.9.9.9:65536",
            "https://1.1.1.1/a b",
            "https://1.1.1.1/<bad>",
            "https://1.1.1.1/../query",
            "https://1.1.1.1?x=1",
        ] {
            assert!(
                resolve_dns(DnsPreset::Custom, &["9.9.9.9".into(), bad.into()]).is_err(),
                "{bad}"
            );
        }
    }

    #[test]
    fn adapter_never_uses_ipv6_or_encrypted_urls() {
        for first in [
            "2001:db8::1",
            "https://1.1.1.1/dns-query",
            "tls://[2606:4700:4700::1111]:853",
        ] {
            let only = resolve_dns(DnsPreset::Custom, &[first.into()]).unwrap();
            assert_eq!(only.adapter, ["1.1.1.1", "8.8.8.8"]);
            let mixed = resolve_dns(DnsPreset::Custom, &[first.into(), "9.9.9.9".into()]).unwrap();
            assert_eq!(mixed.adapter, ["9.9.9.9"]);
            assert_eq!(mixed.remote, only.remote);
        }
    }
}
