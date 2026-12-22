#![cfg_attr(not(test), windows_subsystem = "windows")]

mod platform;
#[cfg(test)]
mod tests;

use anyhow::{ensure, Context, Result};
use buster_core::services::{
    native_update::{
        check_absolute, inventory, local_data, work_dir, write_json, Job, JOB, RUNNER,
    },
    UpdaterService,
};
use std::{
    fs,
    path::{Path, PathBuf},
    thread,
    time::Duration,
};

trait System {
    fn wait(&mut self, job: &Job) -> Result<()>;
    fn running(&mut self) -> Result<Option<bool>>;
    fn stop(&mut self) -> Result<()>;
    fn start(&mut self) -> Result<()>;
    fn launch(&mut self, exe: &Path) -> Result<()>;
}

fn main() -> Result<()> {
    let args: Vec<_> = std::env::args_os().skip(1).collect();
    ensure!(
        args.len() == 2 && args[0] == "--job",
        "Expected --job <path>"
    );
    let local = local_data()?;
    let path = Path::new(&args[1]);
    check_absolute(path)?;
    ensure!(path == work_dir(&local).join(JOB), "Unexpected job path");
    let job: Job = serde_json::from_slice(&fs::read(path)?)?;
    job.validate(&local)?;
    execute(&job, &local, &mut platform::Windows::default())?;
    let runner = work_dir(&local).join(RUNNER);
    if std::env::current_exe()?.canonicalize()? == runner.canonicalize()? {
        if let Err(e) = platform::schedule_delete(&runner) {
            let _ = job.log("cleanup", &format!("Deferred to next startup: {e}"));
        }
    }
    Ok(())
}

fn retry(mut op: impl FnMut() -> std::io::Result<()>) -> std::io::Result<()> {
    for _ in 0..5 {
        match op() {
            Err(e) if matches!(e.raw_os_error(), Some(32 | 33 | 5)) => {
                thread::sleep(Duration::from_millis(200))
            }
            result => return result,
        }
    }
    op()
}

// Same-volume rename keeps the old destination intact until a complete copy is available.
fn replace(src: &Path, dst: &Path, expected: Option<&str>) -> Result<()> {
    let parent = dst.parent().context("Missing parent")?;
    check_absolute(dst)?;
    fs::create_dir_all(parent)?;
    let tmp = parent.join(format!(".{}.tmp", uuid::Uuid::new_v4()));
    let result = (|| -> Result<()> {
        retry(|| fs::copy(src, &tmp).map(|_| ()))?;
        if let Some(hash) = expected {
            ensure!(
                UpdaterService::calculate_sha256(&tmp)? == hash,
                "Copy mismatch: {}",
                src.display()
            );
        }
        retry(|| fs::rename(&tmp, dst))?;
        Ok(())
    })();
    if result.is_err() {
        let _ = fs::remove_file(tmp);
    }
    result.with_context(|| format!("Replacing {}", dst.display()))
}

struct Change {
    path: PathBuf,
    original: Option<String>,
}

fn backup(job: &Job, backup: &Path) -> Result<Vec<Change>> {
    fs::create_dir(backup)?;
    let mut changes = Vec::new();
    for rel in job.hashes.keys() {
        let dst = job.install_dir.join(rel);
        check_absolute(&dst)?;
        let original = if dst.try_exists()? {
            let hash = UpdaterService::calculate_sha256(&dst)?;
            replace(&dst, &backup.join(rel), Some(&hash))?;
            Some(hash)
        } else {
            None
        };
        changes.push(Change {
            path: rel.clone(),
            original,
        });
    }
    Ok(changes)
}

fn rollback(job: &Job, backup: &Path, changes: &[Change]) -> Result<()> {
    let mut errors = Vec::new();
    for entry in changes.iter().rev() {
        let dst = job.install_dir.join(&entry.path);
        let result = match &entry.original {
            Some(hash) => replace(&backup.join(&entry.path), &dst, Some(hash)),
            None => retry(|| fs::remove_file(&dst)).map_err(Into::into),
        };
        if let Err(e) = result {
            errors.push(format!("{}: {e:#}", dst.display()));
        }
    }
    ensure!(
        errors.is_empty(),
        "Rollback incomplete: {}",
        errors.join(", ")
    );
    Ok(())
}

fn record(job: &Job, status: &str, stage: &str, error: Option<&str>) -> Result<()> {
    let _ = job.log(stage, &format!("{status} {}", error.unwrap_or_default()));
    write_json(
        &job.result_path,
        &serde_json::json!({"status":status,"from_version":job.source_version,"to_version":job.target_version,
        "stage":stage,"error":error,"timestamp":chrono::Utc::now()}),
    )
}

fn cleanup_legacy(job: &Job) {
    for name in [
        "hysteria.exe",
        "geoip.dat",
        "geosite.dat",
        "hysteria_config.yaml",
        "cores/hysteria.exe",
        "cores/geoip.dat",
        "cores/geosite.dat",
        "cores/hysteria_config.yaml",
        "EBWebView",
    ] {
        let path = job.install_dir.join(name);
        if path.exists() && check_absolute(&path).is_ok() {
            let r = if name == "EBWebView" {
                fs::remove_dir_all(path)
            } else {
                fs::remove_file(path)
            };
            if let Err(e) = r {
                let _ = job.log("legacy", &format!("{name}: {e}"));
            }
        }
    }
}

fn execute(job: &Job, local: &Path, system: &mut impl System) -> Result<()> {
    job.validate(local)?;
    let work = work_dir(local);
    let backup_dir = work.join(format!("backup-{}", chrono::Utc::now().timestamp_micros()));
    let exe = job.install_dir.join(&job.launch_exe_name);
    let mut stage = "wait_parent";
    let mut exited = false;
    let mut restart = false;
    let mut starting = false;
    let mut changes = Vec::new();
    let mut applied = 0;
    let transaction = (|| -> Result<()> {
        job.log(stage, &format!("pid={}", job.parent_pid))?;
        system.wait(job)?;
        exited = true;
        stage = "validate";
        ensure!(
            inventory(&job.staging_dir)? == job.hashes,
            "Payload changed since verification"
        );
        stage = "stop_service";
        let initial = system.running()?;
        job.log(
            stage,
            &format!(
                "exists={} running={}",
                initial.is_some(),
                initial == Some(true)
            ),
        )?;
        restart = initial == Some(true);
        if restart {
            system.stop()?;
        }
        stage = "backup";
        job.log(stage, &backup_dir.display().to_string())?;
        changes = backup(job, &backup_dir)?;
        stage = "copy";
        for change in &changes {
            let rel = &change.path;
            replace(
                &job.staging_dir.join(rel),
                &job.install_dir.join(rel),
                Some(&job.hashes[rel]),
            )?;
            applied += 1;
        }
        stage = "verify";
        for name in ["BusterVPN.exe", "buster-app.exe"] {
            ensure!(
                UpdaterService::calculate_sha256(&job.install_dir.join(name))?
                    == job.hashes[Path::new(name)],
                "Installed hash mismatch: {name}"
            );
        }
        stage = "start_service";
        if restart && job.restart_service_if_running {
            starting = true;
            system.start()?;
        }
        Ok(())
    })();
    if let Err(e) = transaction {
        let mut detail = format!("{e:#}");
        let mut restored = true;
        if starting {
            if let Err(e) = system.stop() {
                restored = false;
                detail.push_str(&format!(", stop before rollback: {e:#}"));
            }
        }
        if applied > 0 && restored {
            let _ = job.log("rollback", &backup_dir.display().to_string());
            if let Err(e) = rollback(job, &backup_dir, &changes[..applied]) {
                restored = false;
                detail.push_str(&format!(", {e:#}"));
            }
        }
        if restart && restored {
            if let Err(e) = system.start() {
                detail.push_str(&format!(", restore service: {e:#}"));
                restored = false;
            }
        }
        let status = if restored && matches!(stage, "copy" | "verify" | "start_service") {
            "rolled_back"
        } else {
            "failed"
        };
        let written = record(job, status, stage, Some(&detail));
        if exited && (restored || applied == 0) {
            if let Err(e) = system.launch(&exe) {
                let _ = job.log("relaunch_old", &format!("{e:#}"));
            }
        }
        written?;
        anyhow::bail!("{detail}");
    }
    cleanup_legacy(job);
    if let Err(e) = system.launch(&exe) {
        record(job, "failed", "launch", Some(&format!("{e:#}")))?;
        return Err(e);
    }
    record(job, "success", "launch", None)?;
    for result in [
        fs::remove_dir_all(work.join("staging")),
        fs::remove_file(work.join("update.zip")),
        fs::remove_dir_all(backup_dir),
        fs::remove_file(work.join(JOB)),
    ] {
        if let Err(e) = result {
            let _ = job.log("cleanup", &e.to_string());
        }
    }
    Ok(())
}
