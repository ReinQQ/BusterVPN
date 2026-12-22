//! Shared client/runner contract. All destructive cleanup paths derive from the fixed work directory.
use super::updater::{extract_update_zip, ClientUpdateStatus, UpdaterService, CORE_COMPONENTS};
use anyhow::{ensure, Context, Result};
use serde::{Deserialize, Serialize};
use std::{
    collections::BTreeMap,
    fs,
    io::Write,
    path::{Component, Path, PathBuf},
};

pub const RUNNER: &str = "buster-updater-runner.exe";
pub const JOB: &str = "update-job.json";
pub const REQUIRED: &[&str] = &[
    "BusterVPN.exe",
    "buster-app.exe",
    "buster_ffi.dll",
    "resources.pri",
    "buster-service.exe",
    "busterctl.exe",
    "buster-updater.exe",
];

#[derive(Debug, Serialize, Deserialize)]
pub struct Job {
    pub parent_pid: u32,
    pub source_version: String,
    pub target_version: String,
    pub staging_dir: PathBuf,
    pub install_dir: PathBuf,
    pub launch_exe_name: String,
    pub service_name: String,
    pub restart_service_if_running: bool,
    pub log_path: PathBuf,
    pub result_path: PathBuf,
    pub hashes: BTreeMap<PathBuf, String>,
}

pub fn local_data() -> Result<PathBuf> {
    let local = PathBuf::from(std::env::var_os("LOCALAPPDATA").context("Missing LOCALAPPDATA")?);
    check_absolute(&local)?;
    Ok(local)
}
pub fn work_dir(local: &Path) -> PathBuf {
    local.join("Temp/BusterVPN_Update")
}
pub fn logs(local: &Path) -> PathBuf {
    local.join("BusterVPN/logs")
}

pub fn check_absolute(path: &Path) -> Result<()> {
    ensure!(
        path.is_absolute() && !path.components().any(|c| matches!(c, Component::ParentDir)),
        "Invalid absolute path: {}",
        path.display()
    );
    for parent in path.ancestors() {
        check_regular(parent)?;
    }
    Ok(())
}

pub fn check_regular(path: &Path) -> Result<()> {
    let meta = match fs::symlink_metadata(path) {
        Ok(meta) => meta,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()),
        Err(e) => return Err(e.into()),
    };
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        ensure!(
            meta.file_attributes() & 0x400 == 0,
            "Reparse point: {}",
            path.display()
        );
    }
    ensure!(!meta.is_symlink(), "Link: {}", path.display());
    Ok(())
}

fn visit(path: &Path, file: &mut impl FnMut(&Path) -> Result<()>) -> Result<()> {
    check_regular(path)?;
    for item in fs::read_dir(path)? {
        let item = item?;
        let p = item.path();
        check_regular(&p)?;
        if item.file_type()?.is_dir() {
            visit(&p, file)?;
        } else {
            file(&p)?;
        }
    }
    Ok(())
}

pub fn check_tree(path: &Path) -> Result<()> {
    visit(path, &mut |_| Ok(()))
}

pub fn inventory(root: &Path) -> Result<BTreeMap<PathBuf, String>> {
    let mut files = BTreeMap::new();
    visit(root, &mut |p| {
        let rel = p.strip_prefix(root)?;
        let name = rel
            .file_name()
            .context("missing file name")?
            .to_string_lossy()
            .to_ascii_lowercase();
        if matches!(
            name.as_str(),
            "profiles.dat" | "subscriptions.dat" | "settings.json"
        ) || (name == "xray.exe" && rel != Path::new("cores/xray.exe"))
        {
            return Ok(());
        }
        ensure!(!rel.to_string_lossy().contains(':'), "Invalid payload name");
        files.insert(rel.to_owned(), UpdaterService::calculate_sha256(p)?);
        Ok(())
    })?;
    for p in REQUIRED.iter().map(PathBuf::from).chain(
        CORE_COMPONENTS
            .iter()
            .map(|name| Path::new("cores").join(name)),
    ) {
        ensure!(
            files.contains_key(&p) && root.join(&p).metadata()?.len() > 0,
            "Missing or empty {}",
            p.display()
        );
    }
    Ok(files)
}

impl Job {
    pub fn validate(&self, local: &Path) -> Result<()> {
        for p in [
            &self.staging_dir,
            &self.install_dir,
            &self.log_path,
            &self.result_path,
        ] {
            check_absolute(p)?;
        }
        let outer = work_dir(local).join("staging");
        ensure!(
            self.staging_dir == outer || self.staging_dir.parent() == Some(&outer),
            "Unexpected staging root"
        );
        ensure!(
            self.log_path == logs(local).join("updater.log")
                && self.result_path == logs(local).join("last_update_result.json"),
            "Invalid log paths"
        );
        ensure!(
            self.service_name == "BusterVPNService"
                && self.launch_exe_name == "BusterVPN.exe"
                && self.parent_pid != 0
                && !self.source_version.is_empty()
                && !self.target_version.is_empty(),
            "Invalid job metadata"
        );
        let install = self.install_dir.canonicalize()?;
        let work = work_dir(local).canonicalize()?;
        ensure!(
            !install.starts_with(&work)
                && !work.starts_with(&install)
                && self.install_dir.join("BusterVPN.exe").is_file(),
            "Invalid installation"
        );
        Ok(())
    }
    pub fn log(&self, stage: &str, message: &str) -> Result<()> {
        fs::create_dir_all(self.log_path.parent().context("log directory")?)?;
        let mut f = fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.log_path)?;
        writeln!(
            f,
            "{}",
            serde_json::json!({"timestamp":chrono::Utc::now(),"stage":stage,"message":message,"from":self.source_version,"to":self.target_version})
        )?;
        Ok(())
    }
}

pub fn write_json(path: &Path, value: &impl Serialize) -> Result<()> {
    let tmp = path.with_extension(format!("{}.tmp", uuid::Uuid::new_v4()));
    let mut out = fs::File::create_new(&tmp)?;
    let result = (|| -> Result<()> {
        serde_json::to_writer(&mut out, value)?;
        out.sync_all()?;
        drop(out);
        fs::rename(&tmp, path)?;
        Ok(())
    })();
    if result.is_err() {
        let _ = fs::remove_file(tmp);
    }
    result
}

// Keep the job and executable read-only until WinUI exits, including across UAC retries.
pub struct Prepared {
    pub response: serde_json::Value,
    pub locks: [fs::File; 2],
}

fn pin_file(path: &Path) -> Result<fs::File> {
    let mut opts = fs::OpenOptions::new();
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        opts.share_mode(1); // FILE_SHARE_READ
    }
    Ok(opts.read(true).open(path)?)
}

pub async fn prepare(pin: &ClientUpdateStatus) -> Result<Prepared> {
    let local = local_data()?;
    let work = work_dir(&local);
    let install = std::env::current_exe()?
        .parent()
        .context("No client directory")?
        .to_owned();
    for p in [
        &install,
        &work,
        &work.join("staging"),
        &work.join(RUNNER),
        &work.join(JOB),
    ] {
        check_absolute(p)?;
    }
    let download = UpdaterService::new()
        .download_client_update_to_dir(&work, pin)
        .await?;
    stage(&local, install, &pin.current_version, download)
}

fn stage(
    local: &Path,
    install: PathBuf,
    source: &str,
    download: super::updater::DownloadedUpdateInfo,
) -> Result<Prepared> {
    let work = work_dir(local);
    let zip = Path::new(&download.zip_path);
    let _archive = pin_file(zip)?;
    ensure!(
        UpdaterService::calculate_sha256(zip)? == download.sha256,
        "Archive changed before extraction"
    );
    let root = extract_update_zip(zip, &work.join("staging"))?;
    let updater = root.join("buster-updater.exe");
    if !updater.try_exists()? {
        fs::copy(install.join("buster-updater.exe"), &updater)?;
    }
    let job = Job {
        parent_pid: std::process::id(),
        source_version: source.into(),
        target_version: download.version,
        install_dir: install,
        hashes: inventory(&root)?,
        staging_dir: root,
        launch_exe_name: "BusterVPN.exe".into(),
        service_name: "BusterVPNService".into(),
        restart_service_if_running: true,
        log_path: logs(local).join("updater.log"),
        result_path: logs(local).join("last_update_result.json"),
    };
    job.validate(local)?;
    let runner = work.join(RUNNER);
    let job_path = work.join(JOB);
    let tmp = work.join(format!("{}.tmp", uuid::Uuid::new_v4()));
    if let Err(e) = fs::copy(updater, &tmp).and_then(|_| fs::rename(&tmp, &runner)) {
        let _ = fs::remove_file(&tmp);
        return Err(e.into());
    }
    write_json(&job_path, &job)?;
    let locks = [pin_file(&runner)?, pin_file(&job_path)?];
    ensure!(
        UpdaterService::calculate_sha256(&runner)? == job.hashes[Path::new("buster-updater.exe")]
            && fs::read(&job_path)? == serde_json::to_vec(&job)?,
        "Prepared updater changed"
    );
    job.log("prepared", "Archive verified and staged")?;
    Ok(Prepared {
        response: serde_json::json!({"runner_path":runner,"job_path":job_path,"has_service":job.staging_dir.join("buster-service.exe").is_file()}),
        locks,
    })
}

#[cfg(all(test, windows))]
mod tests {
    use super::*;
    use std::os::windows::process::CommandExt;

    #[test]
    fn native_job_locks_runner_and_supports_installed_fallback() -> Result<()> {
        let local = std::env::temp_dir().join(uuid::Uuid::new_v4().to_string());
        let work = work_dir(&local);
        let install = local.join("installed");
        let payload = work.join("wrapper");
        fs::create_dir_all(&install)?;
        fs::create_dir_all(payload.join("cores"))?;
        for component in REQUIRED {
            if *component != "buster-updater.exe" {
                fs::write(payload.join(component), "new")?;
            }
        }
        for core in CORE_COMPONENTS {
            fs::write(payload.join("cores").join(core), "new")?;
        }
        fs::write(install.join("BusterVPN.exe"), "old")?;
        fs::write(install.join("buster-updater.exe"), "runner")?;
        let zip = work.join("update.zip");
        let result = std::process::Command::new("tar.exe")
            .creation_flags(0x0800_0000)
            .args(["-a", "-cf"])
            .arg(&zip)
            .arg("-C")
            .arg(&work)
            .arg("wrapper")
            .status()?;
        assert!(result.success());
        let prepared = stage(
            &local,
            install,
            "2.2",
            super::super::updater::DownloadedUpdateInfo {
                version: "2.2.1".into(),
                download_url: "https://example.invalid/test.zip".into(),
                sha256: UpdaterService::calculate_sha256(&zip)?,
                zip_path: zip.to_string_lossy().into_owned(),
            },
        )?;
        let job: Job = serde_json::from_slice(&fs::read(work.join(JOB))?)?;
        assert_eq!(job.staging_dir, work.join("staging/wrapper"));
        assert_eq!(prepared.response["has_service"], true);
        assert_eq!(fs::read_to_string(work.join(RUNNER))?, "runner");
        assert!(fs::write(work.join(RUNNER), "changed").is_err());
        assert!(fs::write(work.join(JOB), "changed").is_err());
        drop(prepared);
        fs::remove_dir_all(local)?;
        Ok(())
    }
}
