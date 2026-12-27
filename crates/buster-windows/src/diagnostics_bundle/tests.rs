use super::*;
use crate::{LogLevel, LogStream};
use zip::ZipArchive;

fn fixture(case: &str) -> Result<PathBuf> {
    let dir = std::env::temp_dir().join(format!(
        "buster-zip-{case}-{}-{}",
        std::process::id(),
        Local::now().format("%s%f")
    ));
    fs::create_dir(&dir)?;
    Ok(dir)
}

fn offline() -> ServiceData {
    ServiceData {
        logs: None,
        conflicts: None,
        active: None,
    }
}

#[test]
fn partial_bundle_reports_missing_and_refuses_overwrite() -> Result<()> {
    let dir = fixture("partial")?;
    fs::write(dir.join("winui_startup.log"), "startup error 1060")?;
    fs::write(dir.join("settings.json"), r#"{"password":"broken"#)?;
    let path = dir.join("logs/report.zip");
    let result = write_bundle(&dir, &dir.join("runtime"), &path, offline())?;
    assert_eq!(
        result.included,
        ["winui_startup.log", "environment.json", "manifest.txt"]
    );
    let mut zip = ZipArchive::new(File::open(&path)?)?;
    let mut manifest = String::new();
    zip.by_name("manifest.txt")?.read_to_string(&mut manifest)?;
    assert_eq!(result.missing.len(), 8);
    for name in result.missing {
        assert!(manifest.contains(name));
    }
    assert!(manifest.contains("GetLogs unavailable"));
    assert!(write_bundle(&dir, &dir.join("runtime"), &path, offline()).is_err());
    drop(zip);
    fs::remove_dir_all(dir)?;
    Ok(())
}

#[test]
fn every_zip_entry_is_sanitized() -> Result<()> {
    let dir = fixture("secrets")?;
    fs::create_dir(dir.join("logs"))?;
    fs::create_dir(dir.join("runtime"))?;
    let link = "https://subscription.example/path/CANARY?token=CANARY";
    let config = json!({
        "password":"CANARY with spaces", "url":link, "private_key":"CANARY",
        "outbounds":[
            {"server":"127.0.0.1","port":10810},
            {"server":"172.19.0.5","password":"CANARY"},
            {"server":"remote.example","uuid":"CANARY","tls":{"server_name":"CANARY","publicKey":"CANARY","short_id":"CANARY"}},
            {"server":"203.0.113.12","preshared_key":"CANARY"},
            {"server":"2001:db8::123","sid":"CANARY","sni":"CANARY","pbk":"CANARY"}
        ],
        "endpoints":[{"peers":[{"address":"CANARY","pre_shared_key":"CANARY"}]}],
        "route":{"rule_set":[{"tag":"geosite-ru"},{"tag":"geoip-ru"}]}
    });
    for name in [
        "settings.json",
        "runtime/singbox_config.json",
        "logs/last_update_result.json",
    ] {
        fs::write(dir.join(name), serde_json::to_vec(&config)?)?;
    }
    let log = format!(
        r#"error 0x80070005 127.0.0.1 172.19.0.5 geosite-ru
password="two \"quoted\" CANARY words" PRIVATE_KEY=CANARY sid:CANARY pbk=CANARY sni=CANARY
password="multiline
CANARY"
{link} VLESS://CANARY@remote.example:443 203.0.113.12 [2001:db8::123]:443
12345678-9abc-4def-8123-a123456789ab"#
    );
    fs::write(dir.join("winui_startup.log"), &log)?;
    fs::write(dir.join("logs/service.log"), &log)?;
    fs::write(dir.join("logs/service.log.1"), &log)?;
    fs::write(
        dir.join("logs/updater.log"),
        json!({"message":log,"password":"quoted \" CANARY string"}).to_string(),
    )?;
    let mut service = offline();
    service.logs = Some(vec![LogLine::new(log, LogStream::Stderr, LogLevel::Error)]);
    let path = dir.join("out.zip");
    let result = write_bundle(&dir, &dir.join("runtime"), &path, service)?;
    assert_eq!(result.missing, ["conflicts.json"]);
    let mut zip = ZipArchive::new(File::open(&path)?)?;
    assert_eq!(zip.len(), result.included.len());
    for i in 0..zip.len() {
        let mut entry = zip.by_index(i)?;
        let mut text = String::new();
        entry.read_to_string(&mut text)?;
        let name = &*entry.name()?;
        if name.ends_with(".json") {
            serde_json::from_str::<Value>(&text)?;
        }
        for secret in [
            "canary",
            "password",
            "uuid",
            "private_key",
            "vless://",
            "https://",
            "remote.example",
            "203.0.113.12",
            "2001:db8::123",
            "12345678-9abc",
        ] {
            assert!(
                !text.to_lowercase().contains(secret),
                "{} leaked {secret}",
                name
            );
        }
        if !matches!(name, "environment.json" | "manifest.txt") {
            for kept in ["127.0.0.1", "172.19.0.5", "geosite-ru"] {
                assert!(text.contains(kept), "{} lost {kept}", name);
            }
        }
        if name.ends_with(".log") || name == "service_logs.json" {
            assert!(text.contains("0x80070005"));
        }
    }
    drop(zip);
    fs::remove_dir_all(dir)?;
    Ok(())
}

#[test]
fn text_masks_all_link_schemes_and_credential_forms() -> Result<()> {
    let redact = Redactor::new()?;
    for scheme in [
        "https",
        "http",
        "vless",
        "vmess",
        "trojan",
        "ss",
        "hy2",
        "hysteria2",
        "tuic",
        "wg",
    ] {
        let text = format!("{scheme}://user:CANARY@host/path?id=CANARY#test");
        assert_eq!(redact.text(&text), "[redacted]");
        assert_eq!(redact.text(&text.replace('/', r"\/")), "[redacted]");
    }
    for key in [
        "uuid",
        "password",
        "private_key",
        "publicKey",
        "shortId",
        "short_key",
        "preshared_key",
        "pre_shared_key",
        "sid",
        "pbk",
        "sni",
    ] {
        let text = format!(r#"failure "{key}": "with spaces CANARY" code=10061"#);
        let clean = redact.text(&text);
        assert!(
            clean.contains("10061") && !clean.contains("CANARY"),
            "{key}"
        );
    }
    Ok(())
}

#[test]
fn restarted_service_keeps_disk_trace_with_empty_ipc_logs() -> Result<()> {
    let dir = fixture("restart")?;
    fs::create_dir(dir.join("logs"))?;
    let trace = "[watchdog] xray.exe (pid=123) exited unexpectedly with code 2 (0x00000002)";
    fs::write(dir.join("logs/service.log.1"), trace)?;
    fs::write(dir.join("logs/service.log"), "restarted")?;
    let mut service = offline();
    service.logs = Some(vec![]);
    let path = dir.join("out.zip");
    write_bundle(&dir, &dir.join("runtime"), &path, service)?;
    let mut zip = ZipArchive::new(File::open(&path)?)?;
    for (name, expected) in [
        ("service_logs.json", "[]"),
        ("service.log.1", trace),
        ("service.log", "restarted"),
    ] {
        let mut text = String::new();
        zip.by_name(name)?.read_to_string(&mut text)?;
        assert_eq!(text.trim(), expected);
    }
    drop(zip);
    fs::remove_dir_all(dir)?;
    Ok(())
}
