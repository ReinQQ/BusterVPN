use super::*;
use crate::{
    assets::ADBLOCK_SRS,
    models::*,
    parsing::parse_share_link,
    search::{apply_routing_preset, RoutingPreset},
};
use serde_json::{json, Value};
use std::{fs, path::Path, process::Command};

const MODES: [(&str, RoutingPreset); 3] = [
    ("AllTraffic", RoutingPreset::AllTraffic),
    ("AllExceptRu", RoutingPreset::AllExceptRu),
    ("OnlySelectedApps", RoutingPreset::SelectedServicesOnly),
];

fn build(
    mode: RoutingPreset,
    preset: DnsPreset,
    custom: &[String],
    ads: bool,
    dir: Option<&Path>,
) -> Value {
    let parsed =
        parse_share_link("hysteria2://test@edge.example.org:443/?sni=example.org#Test").unwrap();
    let mut settings = AppSettings::default();
    apply_routing_preset(&mut settings, mode);
    let mut params = SingboxBuildParams::new(&parsed, RoutingMode::TunAndSystemProxy);
    params.bypass_ru = settings.bypass_ru;
    params.routing_rules = &settings.routing_rules;
    params.split_tunneling = Some(settings.split_tunneling);
    params.dns_preset = preset;
    params.dns_servers = Some(custom.to_vec());
    params.adblock_enabled = ads;
    params.working_dir = dir;
    serde_json::from_str(&build_singbox_config(&params).unwrap()).unwrap()
}

#[test]
fn default_matches_v22_dns_and_adapter_in_all_modes() {
    // Captured from the unmodified v2.2 generator, before adding preset support.
    let expected: Value = serde_json::from_str(include_str!("dns_v22.json")).unwrap();
    for (i, (name, mode)) in MODES.into_iter().enumerate() {
        let config = build(mode, DnsPreset::Default, &[], false, None);
        let adapter = resolve_dns(DnsPreset::Default, &[]).unwrap().adapter;
        assert_eq!(
            json!({"dns":config["dns"],"adapter":adapter}),
            expected[i],
            "{name}"
        );
    }
}

#[test]
fn sing_box_dns_adblock_matrix() {
    use DnsPreset::*;
    let cores = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../cores");
    let exe = cores.join("sing-box.exe");
    let dir = std::env::temp_dir().join(format!("buster-check-{}", uuid::Uuid::new_v4()));
    fs::create_dir(&dir).unwrap();
    for name in ["geosite-ru.srs", "geoip-ru.srs"] {
        if cores.join(name).is_file() {
            fs::copy(cores.join(name), dir.join(name)).unwrap();
        } else {
            fs::write(dir.join(name), b"mock").unwrap();
        }
    }
    let source = dir.join("ads.json");
    let ads = dir.join(ADBLOCK_SRS);
    fs::write(
        &source,
        r#"{"version":3,"rules":[{"domain_suffix":["ads.example.org"]}]}"#,
    )
    .unwrap();
    for (state, enabled, present) in [
        ("off", false, true),
        ("present", true, true),
        ("missing", true, false),
    ] {
        if !present {
            fs::remove_file(&ads).unwrap();
        } else if !ads.exists() {
            if exe.is_file() {
                let output = Command::new(&exe)
                    .args(["rule-set", "compile", "-o"])
                    .arg(&ads)
                    .arg(&source)
                    .output()
                    .unwrap();
                assert!(
                    output.status.success(),
                    "{}",
                    String::from_utf8_lossy(&output.stderr)
                );
            } else {
                fs::write(&ads, b"mock").unwrap();
            }
        }
        for (label, preset, input, transport, ip, expected_adapter) in [
            (
                "Default",
                Default,
                "",
                "udp",
                "1.1.1.1",
                ["1.1.1.1", "8.8.8.8"],
            ),
            (
                "Cloudflare",
                Cloudflare,
                "",
                "udp",
                "1.1.1.1",
                ["1.1.1.1", "1.0.0.1"],
            ),
            (
                "Quad9",
                Quad9,
                "",
                "udp",
                "9.9.9.9",
                ["9.9.9.9", "149.112.112.112"],
            ),
            (
                "AdGuard",
                AdGuard,
                "",
                "udp",
                "94.140.14.14",
                ["94.140.14.14", "94.140.15.15"],
            ),
            (
                "Custom-v4",
                Custom,
                "8.8.4.4",
                "udp",
                "8.8.4.4",
                ["8.8.4.4", ""],
            ),
            (
                "Custom-v6",
                Custom,
                "2606:4700:4700::1111",
                "udp",
                "2606:4700:4700::1111",
                ["1.1.1.1", "8.8.8.8"],
            ),
            (
                "Custom-DoH",
                Custom,
                "https://1.1.1.1/dns-query",
                "https",
                "1.1.1.1",
                ["1.1.1.1", "8.8.8.8"],
            ),
            (
                "Custom-DoT",
                Custom,
                "tls://[2620:fe::fe]:853",
                "tls",
                "2620:fe::fe",
                ["1.1.1.1", "8.8.8.8"],
            ),
        ] {
            let custom: Vec<String> = (!input.is_empty())
                .then(|| input.to_string())
                .into_iter()
                .collect();
            let adapter = resolve_dns(preset, &custom).unwrap().adapter;
            assert_eq!(
                adapter,
                expected_adapter
                    .into_iter()
                    .filter(|s| !s.is_empty())
                    .collect::<Vec<_>>()
            );
            for (name, mode) in MODES {
                let config = build(mode, preset, &custom, enabled, Some(&dir));
                let dns = &config["dns"];
                assert_eq!(dns["servers"][0]["server"], ip);
                assert_eq!(dns["servers"][0]["type"], transport);
                assert_eq!(dns["servers"][0]["detour"], "proxy");
                assert_eq!(
                    dns["servers"][1],
                    json!({"tag":"local","type":"udp","server":"77.88.8.8"})
                );
                assert_eq!(
                    dns["rules"][0],
                    json!({"domain":IP_AND_LEAK_CHECK_DOMAINS,"server":"remote"})
                );
                assert_eq!(
                    dns["final"],
                    if name == "OnlySelectedApps" {
                        "local"
                    } else {
                        "remote"
                    }
                );
                if preset != Default {
                    assert_eq!(
                        dns["rules"][1],
                        json!({"domain":["edge.example.org"],"server":"local"})
                    );
                    assert_eq!(
                        dns["rules"][2],
                        json!({"domain":BUSTER_CONTROL_DOMAINS,"server":"local"})
                    );
                }
                if name == "AllExceptRu" {
                    assert!(dns["rules"]
                        .as_array()
                        .unwrap()
                        .contains(&json!({"rule_set":["geosite-ru"],"server":"local"})));
                }
                let route = &config["route"];
                assert_eq!(route["default_domain_resolver"], "local");
                let sets = route["rule_set"].as_array().unwrap();
                let rules = route["rules"].as_array().unwrap();
                let reject = rules
                    .iter()
                    .position(|r| r["rule_set"] == json!(["geosite-ads"]));
                assert_eq!(
                    sets.iter().any(|r| r["tag"] == "geosite-ads"),
                    enabled && present
                );
                assert_eq!(reject.is_some(), enabled && present);
                if let Some(at) = reject {
                    assert_eq!(rules[at]["action"], "reject");
                    assert_eq!(rules[0]["action"], "sniff");
                    assert_eq!(rules[1]["action"], "hijack-dns");
                    assert_eq!(rules[2]["domain"], json!(IP_AND_LEAK_CHECK_DOMAINS));
                    assert!(rules[..at].iter().any(|r| r["process_name"]
                        == json!(["xray.exe", "sing-box.exe", "buster-service.exe"])
                        && r["outbound"] == "direct"));
                    assert!(rules[..at]
                        .iter()
                        .any(|r| r["domain"] == json!(BUSTER_CONTROL_DOMAINS)
                            && r["outbound"] == "direct"
                            && r.get("process_name").is_none()));
                }
                if exe.is_file() {
                    let path = dir.join("config.json");
                    fs::write(&path, serde_json::to_vec(&config).unwrap()).unwrap();
                    let output = Command::new(&exe)
                        .args(["check", "-c"])
                        .arg(path)
                        .current_dir(&dir)
                        .output()
                        .unwrap();
                    assert!(
                        output.status.success(),
                        "{label} {name} {state}: {}",
                        String::from_utf8_lossy(&output.stderr)
                    );
                    println!("CHECK {label} {name} {state} exit=0");
                }
            }
        }
    }
    fs::remove_dir_all(dir).unwrap();
}
