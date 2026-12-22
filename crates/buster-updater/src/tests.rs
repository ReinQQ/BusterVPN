use super::*;
use buster_core::services::{
    native_update::{logs, REQUIRED},
    CORE_COMPONENTS,
};
use std::os::windows::fs::OpenOptionsExt;

#[derive(Default)]
struct Simulated {
    wait_child: bool,
    starts: usize,
    stops: usize,
    reject_start: bool,
    reject_stop: bool,
    reject_launch: bool,
    inactive: bool,
    launches: Vec<String>,
}

impl System for Simulated {
    fn wait(&mut self, job: &Job) -> Result<()> {
        if self.wait_child {
            platform::wait_parent(job.parent_pid, &job.install_dir)?;
        }
        Ok(())
    }
    fn running(&mut self) -> Result<Option<bool>> {
        Ok(Some(!self.inactive))
    }
    fn stop(&mut self) -> Result<()> {
        self.stops += 1;
        ensure!(!self.reject_stop, "Win32 1460");
        Ok(())
    }
    fn start(&mut self) -> Result<()> {
        self.starts += 1;
        ensure!(
            !self.reject_start || self.starts > 1,
            "simulated startup failure"
        );
        Ok(())
    }
    fn launch(&mut self, exe: &Path) -> Result<()> {
        self.launches.push(fs::read_to_string(exe)?);
        ensure!(!self.reject_launch, "client exited");
        Ok(())
    }
}

struct Fixture {
    local: PathBuf,
    job: Job,
}
const PROTECTED: [&str; 4] = [
    "profiles.dat",
    "subscriptions.dat",
    "settings.json",
    "xray.exe",
];
impl Fixture {
    fn new() -> Result<Self> {
        let local = std::env::temp_dir().join(uuid::Uuid::new_v4().to_string());
        let work = work_dir(&local);
        let staging_dir = work.join("staging/BusterVPN-v2.2.1");
        let install_dir = local.join("Program Files/BusterVPN");
        for (root, version) in [(&install_dir, "2.2"), (&staging_dir, "2.2.1")] {
            fs::create_dir_all(root.join("cores"))?;
            for name in REQUIRED.iter().chain(&PROTECTED) {
                fs::write(root.join(name), version)?;
            }
            for name in CORE_COMPONENTS {
                fs::write(root.join("cores").join(name), version)?;
            }
        }
        fs::write(staging_dir.join("additional.dll"), "new")?;
        fs::write(install_dir.join("hysteria.exe"), "old")?;
        fs::write(work.join("update.zip"), "archive")?;
        let job = Job {
            parent_pid: 1,
            source_version: "2.2".into(),
            target_version: "2.2.1".into(),
            hashes: inventory(&staging_dir)?,
            staging_dir,
            install_dir,
            launch_exe_name: "BusterVPN.exe".into(),
            service_name: "BusterVPNService".into(),
            restart_service_if_running: true,
            log_path: logs(&local).join("updater.log"),
            result_path: logs(&local).join("last_update_result.json"),
        };
        write_json(&work.join(JOB), &job)?;
        job.log("fixture", "keep prior log")?;
        Ok(Self { local, job })
    }
    fn verify(&self, status: &str) -> Result<()> {
        let result: serde_json::Value = serde_json::from_slice(&fs::read(&self.job.result_path)?)?;
        assert_eq!(result["status"], status);
        let log = fs::read_to_string(&self.job.log_path)?;
        assert!(log.contains("keep prior log") && log.contains(status));
        let success = status == "success";
        for rel in self.job.hashes.keys() {
            let dst = self.job.install_dir.join(rel);
            if rel == Path::new("additional.dll") {
                assert_eq!(dst.exists(), success);
            } else {
                assert_eq!(
                    fs::read_to_string(dst)?,
                    if success { "2.2.1" } else { "2.2" }
                );
            }
        }
        for name in PROTECTED {
            assert_eq!(fs::read_to_string(self.job.install_dir.join(name))?, "2.2");
        }
        assert_eq!(self.job.install_dir.join("hysteria.exe").exists(), !success);
        Ok(())
    }
}
impl Drop for Fixture {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.local);
    }
}

#[test]
fn dummy_child() {
    if std::env::var_os("BUSTER_TEST_CHILD").is_some() {
        thread::sleep(Duration::from_millis(450));
    }
}

#[test]
fn update_22_to_221_waits_and_cleans_nested_root() -> Result<()> {
    let mut f = Fixture::new()?;
    let mut child = std::process::Command::new(std::env::current_exe()?)
        .args(["--exact", "tests::dummy_child"])
        .env("BUSTER_TEST_CHILD", "1")
        .spawn()?;
    f.job.parent_pid = child.id();
    let mut os = Simulated {
        wait_child: true,
        ..Default::default()
    };
    execute(&f.job, &f.local, &mut os)?;
    assert!(child.try_wait()?.is_some());
    assert_eq!(os.launches, ["2.2.1"]);
    assert_eq!((os.starts, os.stops), (1, 1));
    f.verify("success")?;
    assert_eq!(fs::read_dir(work_dir(&f.local))?.count(), 0);
    Ok(())
}

#[test]
fn locked_destination_rolls_back_every_change() -> Result<()> {
    let f = Fixture::new()?;
    let _lock = fs::OpenOptions::new()
        .read(true)
        .share_mode(1)
        .open(f.job.install_dir.join("resources.pri"))?;
    let mut os = Simulated::default();
    assert!(execute(&f.job, &f.local, &mut os).is_err());
    f.verify("rolled_back")?;
    assert_eq!(os.launches, ["2.2"]);
    assert_eq!((os.starts, os.stops), (1, 1));
    assert!(fs::read_to_string(&f.job.log_path)?.contains("rollback"));
    assert!(f.job.staging_dir.exists());
    Ok(())
}

#[test]
fn service_start_failure_restores_old_service() -> Result<()> {
    let f = Fixture::new()?;
    let mut os = Simulated {
        reject_start: true,
        ..Default::default()
    };
    assert!(execute(&f.job, &f.local, &mut os).is_err());
    f.verify("rolled_back")?;
    assert_eq!((os.starts, os.stops), (2, 2));
    Ok(())
}

#[test]
fn incomplete_or_relative_job_never_stops_service() -> Result<()> {
    let mut f = Fixture::new()?;
    let mut os = Simulated::default();
    fs::remove_file(f.job.staging_dir.join("busterctl.exe"))?;
    assert!(execute(&f.job, &f.local, &mut os).is_err());
    f.verify("failed")?;
    f.job.log_path = "relative".into();
    assert!(f.job.validate(&f.local).is_err());
    assert_eq!(os.stops, 0);
    Ok(())
}

#[test]
fn stop_timeout_aborts_before_backup() -> Result<()> {
    let f = Fixture::new()?;
    let mut os = Simulated {
        reject_stop: true,
        ..Default::default()
    };
    assert!(execute(&f.job, &f.local, &mut os).is_err());
    f.verify("failed")?;
    assert!(fs::read_to_string(&f.job.result_path)?.contains("1460"));
    assert!(!fs::read_dir(work_dir(&f.local))?
        .flatten()
        .any(|e| e.file_name().to_string_lossy().starts_with("backup-")));
    Ok(())
}

#[test]
fn launch_failure_preserves_diagnostics_and_stopped_service() -> Result<()> {
    let f = Fixture::new()?;
    let mut os = Simulated {
        inactive: true,
        reject_launch: true,
        ..Default::default()
    };
    assert!(execute(&f.job, &f.local, &mut os).is_err());
    assert_eq!((os.starts, os.stops), (0, 0));
    let result: serde_json::Value = serde_json::from_slice(&fs::read(&f.job.result_path)?)?;
    assert_eq!(result["status"], "failed");
    assert_eq!(result["stage"], "launch");
    assert!(f.job.staging_dir.exists());
    assert!(work_dir(&f.local).join(JOB).is_file());
    assert!(fs::read_dir(work_dir(&f.local))?
        .flatten()
        .any(|e| e.file_name().to_string_lossy().starts_with("backup-")));
    Ok(())
}
