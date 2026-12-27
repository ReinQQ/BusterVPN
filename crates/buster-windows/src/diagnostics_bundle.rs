//! Fixed inventory of sanitized diagnostics. Never stage unredacted files on disk.
mod redact;

use crate::{check_system_conflicts, BusterServiceClient, ConflictReport, LogLine};
use anyhow::{Context, Result};
use buster_core::{
    assets,
    services::{UpdaterService, CORE_COMPONENTS},
    ConnectionStatus,
};
use chrono::Local;
use redact::Redactor;
use serde::Serialize;
use serde_json::{json, Value};
use std::{
    fs::{self, File},
    io::{Read, Write},
    path::{Path, PathBuf},
    time::Duration,
};
use tokio::{runtime::Handle, time::timeout};
use winreg::{enums::HKEY_LOCAL_MACHINE, RegKey};
use zip::{write::SimpleFileOptions, ZipWriter};

/// Sanitize service records before retaining them or writing them to ProgramData.
pub fn redact_log(input: &str) -> String {
    static REDACTOR: std::sync::OnceLock<Option<Redactor>> = std::sync::OnceLock::new();
    match REDACTOR.get_or_init(|| Redactor::new().ok()) {
        Some(redactor) => redactor.text(input),
        None => "[redacted]".to_owned(),
    }
}

#[derive(Serialize)]
pub struct DiagnosticsBundle {
    pub path: PathBuf,
    pub included: Vec<&'static str>,
    pub missing: Vec<&'static str>,
}

fn environment(root: &Path, runtime: &Path) -> Value {
    let build = RegKey::predef(HKEY_LOCAL_MACHINE)
        .open_subkey(r"SOFTWARE\Microsoft\Windows NT\CurrentVersion")
        .and_then(|key| key.get_value::<String, _>("CurrentBuildNumber"))
        .ok();
    let mut dirs = vec![runtime.to_owned(), root.join("runtime")];
    dirs.extend(assets::cores_search_dirs());
    dirs.push(root.join("cores"));
    let mut cores = serde_json::Map::new();
    for &name in CORE_COMPONENTS {
        let path = dirs
            .iter()
            .map(|dir| dir.join(name))
            .find(|path| path.is_file());
        let hash = path
            .as_deref()
            .and_then(|p| UpdaterService::calculate_sha256(p).ok());
        cores.insert(name.into(), json!({"present":path.is_some(),"sha256":hash}));
    }
    json!({"app_version":env!("CARGO_PKG_VERSION"),"os_build":build,"cores":cores})
}

struct ServiceData {
    logs: Option<Vec<LogLine>>,
    conflicts: Option<ConflictReport>,
    active: Option<bool>,
}

fn collect_service(rt: &Handle) -> ServiceData {
    let (logs, status) = rt.block_on(async {
        let limit = Duration::from_secs(2);
        tokio::join!(
            timeout(limit, BusterServiceClient::get_logs()),
            timeout(limit, BusterServiceClient::get_status())
        )
    });
    let active = status.ok().and_then(Result::ok).map(|s| {
        matches!(
            s.status,
            ConnectionStatus::Connected
                | ConnectionStatus::Connecting
                | ConnectionStatus::Disconnecting
        )
    });
    ServiceData {
        logs: logs.ok().and_then(Result::ok),
        conflicts: check_system_conflicts(active.unwrap_or(false)).ok(),
        active,
    }
}

/// Blocking entry point. Call on the runtime's blocking pool.
pub fn export_diagnostics_zip(
    rt: &Handle,
    root: &Path,
    output: Option<&Path>,
) -> Result<DiagnosticsBundle> {
    let runtime = assets::service_data_dir().join("runtime");
    let path = output.map(Path::to_owned).unwrap_or_else(|| {
        root.join("logs").join(format!(
            "BusterVPN-diagnostics-{}.zip",
            Local::now().format("%Y%m%d-%H%M%S")
        ))
    });
    write_bundle(root, &runtime, &path, collect_service(rt))
}

fn read_source(path: &Path, redact: &Redactor) -> Result<String> {
    const LIMIT: u64 = 8 * 1024 * 1024;
    let mut text = String::new();
    File::open(path)?
        .take(LIMIT + 1)
        .read_to_string(&mut text)?;
    anyhow::ensure!(
        text.len() as u64 <= LIMIT && !text.contains('\0'),
        "unsupported input"
    );
    if path.extension().is_some_and(|ext| ext == "json") {
        // A broken JSON file may have truncated credentials. Never fall back to raw text.
        let mut value: Value = serde_json::from_str(text.trim_start_matches('\u{feff}'))?;
        redact.json(&mut value);
        return Ok(serde_json::to_string_pretty(&value)?);
    }
    // Updater logs are JSON Lines. Preserve structure when possible, and scan
    // unstructured records together so quoted credentials can span lines.
    let mut output = String::new();
    let mut pending = String::new();
    for line in text.lines() {
        if let Ok(mut entry @ (Value::Object(_) | Value::Array(_))) = serde_json::from_str(line) {
            output.push_str(&redact.text(&pending));
            pending.clear();
            redact.json(&mut entry);
            output.push_str(&serde_json::to_string(&entry)?);
            output.push('\n');
        } else {
            pending.push_str(line);
            pending.push('\n');
        }
    }
    output.push_str(&redact.text(&pending));
    Ok(output)
}

fn write_bundle(
    root: &Path,
    runtime: &Path,
    path: &Path,
    service: ServiceData,
) -> Result<DiagnosticsBundle> {
    let redact = Redactor::new()?;
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent)?;
    }
    let file = File::create_new(path).context("cannot create diagnostics ZIP")?;
    let result = write_entries(file, root, runtime, path, service, &redact);
    if result.is_err() {
        let _ = fs::remove_file(path);
    }
    result
}

fn write_entries(
    file: File,
    root: &Path,
    runtime: &Path,
    path: &Path,
    service: ServiceData,
    redact: &Redactor,
) -> Result<DiagnosticsBundle> {
    let mut zip = ZipWriter::new(file);
    let mut included = Vec::new();
    let mut missing = Vec::new();
    let mut manifest = String::new();
    let mut add = |name: &'static str, content: Option<String>, note: &str| -> Result<()> {
        if let Some(text) = content {
            zip.start_file(name, SimpleFileOptions::default())?;
            zip.write_all(text.as_bytes())?;
            included.push(name);
            manifest.push_str(&format!("Included {name}\n"));
        } else {
            missing.push(name);
            manifest.push_str(&format!("Missing {name} ({note})\n"));
        }
        Ok(())
    };
    let service_logs = runtime.parent().context("missing service root")?.join("logs");
    for (name, source) in [
        ("service.log", service_logs.join("service.log")),
        ("service.log.1", service_logs.join("service.log.1")),
        ("winui_startup.log", root.join("winui_startup.log")),
        ("updater.log", root.join("logs/updater.log")),
        (
            "last_update_result.json",
            root.join("logs/last_update_result.json"),
        ),
        ("settings.json", root.join("settings.json")),
        ("singbox_config.json", runtime.join("singbox_config.json")),
    ] {
        add(
            name,
            read_source(&source, redact).ok(),
            "absent, unreadable, invalid or over 8 MiB",
        )?;
    }
    for (name, source, note) in [
        (
            "service_logs.json",
            service.logs.map(serde_json::to_value),
            "GetLogs unavailable or timed out",
        ),
        (
            "conflicts.json",
            service.conflicts.map(serde_json::to_value),
            "conflict check failed",
        ),
    ] {
        let content = source
            .transpose()?
            .map(|mut v| {
                redact.json(&mut v);
                serde_json::to_string_pretty(&v)
            })
            .transpose()?;
        add(name, content, note)?;
    }
    add(
        "environment.json",
        Some(serde_json::to_string_pretty(&environment(root, runtime))?),
        "",
    )?;
    if service.active.is_none() {
        manifest.push_str("GetStatus unavailable. Conflict check assumes an inactive tunnel.\n");
    }
    zip.start_file("manifest.txt", SimpleFileOptions::default())?;
    zip.write_all(manifest.as_bytes())?;
    included.push("manifest.txt");
    zip.finish()?.sync_all()?;
    Ok(DiagnosticsBundle {
        path: path.to_owned(),
        included,
        missing,
    })
}

#[cfg(test)]
mod tests;
