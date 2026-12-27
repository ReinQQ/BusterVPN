use regex::{Captures, Regex};
use serde_json::Value;
use std::net::IpAddr;

const MASK: &str = "[redacted]";

pub(super) struct Redactor {
    secret: Regex,
    assignment: Regex,
    link: Regex,
    uuid: Regex,
    address: Regex,
}

fn local_ip(ip: IpAddr) -> bool {
    match ip.to_canonical() {
        IpAddr::V4(v) => {
            v.is_loopback() || v.is_private() || v.is_link_local() || v.is_unspecified()
        }
        IpAddr::V6(v) => {
            v.is_loopback()
                || v.is_unique_local()
                || v.is_unicast_link_local()
                || v.is_unspecified()
        }
    }
}

fn local_endpoint(value: &str) -> bool {
    let host = value.split('/').next().unwrap_or_default();
    host.eq_ignore_ascii_case("localhost")
        || host.parse::<IpAddr>().is_ok_and(local_ip)
        || host
            .parse::<std::net::SocketAddr>()
            .is_ok_and(|addr| local_ip(addr.ip()))
}

impl Redactor {
    pub(super) fn new() -> Result<Self, regex::Error> {
        let keys = r"(?:[a-z0-9]+[_-])*(?:uuid|password|passwd|private[-_ ]?key|public[-_ ]?key|short[-_ ]?(?:ids?|keys?)|pre[-_ ]?shared[-_ ]?key|sid|pbk|sni|server[-_ ]?name|raw[-_ ]?link|token|authorization|auth|secret|credential|psk)";
        Ok(Self {
            secret: Regex::new(&format!(r"(?i)^(?:{keys})$"))?,
            assignment: Regex::new(&format!(
                r#"(?is)\b{keys}\b["']?\s*(?:[:=]\s*|\s+)(?:bearer\s+)?(?:"(?:\\.|[^"\\])*(?:"|$)|'[^']*(?:'|$)|\[[^\]]*\]|\S+)"#
            ))?,
            link: Regex::new(
                r#"(?i)(?:https?|vless|vmess|trojan|ss|hy2|hysteria2|tuic|wg|wireguard)://[^\s"<>]*"#,
            )?,
            uuid: Regex::new(r"(?i)[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}|\b[0-9a-f]{32}\b")?,
            address: Regex::new(
                r"(?i)(?:[0-9a-f]{0,4}:){2,}[0-9a-f:]*|(?:\d{1,3}\.){3}\d{1,3}|(?:[\pL\pN_-]+\.)+[\pL][\pL\pN-]*",
            )?,
        })
    }

    pub(super) fn text(&self, input: &str) -> String {
        let normalized = input.replace(r"\/", "/");
        let text = self.link.replace_all(&normalized, MASK);
        // Mask ordinary quoted values before normalizing escaped JSON field names.
        let text = self.assignment.replace_all(&text, MASK);
        let text = if text.contains(r#"\""#) {
            let unescaped = text.replace(r#"\""#, "\"");
            std::borrow::Cow::Owned(self.assignment.replace_all(&unescaped, MASK).into_owned())
        } else {
            text
        };
        let text = self.uuid.replace_all(&text, MASK);
        self.address
            .replace_all(&text, |caps: &Captures<'_>| {
                let word = &caps[0];
                if let Ok(ip) = word.parse::<IpAddr>() {
                    if local_ip(ip) {
                        word.to_owned()
                    } else {
                        MASK.to_owned()
                    }
                } else if word.contains(':')
                    || word.ends_with(".rs")
                    || word.ends_with(".exe")
                    || word.ends_with(".dll")
                    || word.ends_with(".srs")
                    || word.ends_with(".json")
                    || word.ends_with(".log")
                {
                    word.to_owned()
                } else {
                    MASK.to_owned()
                }
            })
            .into_owned()
    }

    pub(super) fn json(&self, value: &mut Value) {
        self.visit(value, false, false);
    }

    fn visit(&self, value: &mut Value, outbound: bool, endpoint: bool) {
        match value {
            Value::Object(map) => {
                for (key, mut child) in std::mem::take(map) {
                    if self.secret.is_match(&key) {
                        continue;
                    }
                    let field = key.to_ascii_lowercase();
                    let outbound = outbound || matches!(field.as_str(), "outbounds" | "endpoints");
                    let endpoint = matches!(
                        field.as_str(),
                        "server" | "server_host" | "server_ips" | "host" | "endpoint"
                    ) || outbound
                        && matches!(
                            field.as_str(),
                            "address" | "ip" | "hostname" | "domain" | "peer"
                        );
                    self.visit(&mut child, outbound, endpoint);
                    map.insert(self.text(&key), child);
                }
            }
            Value::Array(values) => {
                for child in values {
                    self.visit(child, outbound, endpoint);
                }
            }
            Value::String(text) if endpoint && !local_endpoint(text) => *text = MASK.into(),
            Value::Number(_) if endpoint => *value = Value::String(MASK.into()),
            Value::String(text) => *text = self.text(text),
            _ => {}
        }
    }
}
