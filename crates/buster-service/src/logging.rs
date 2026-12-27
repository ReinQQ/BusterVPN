use buster_windows::{diagnostics_bundle::redact_log, LogLevel, LogLine, LogStream};
use chrono::Utc;
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::windows::fs::{MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use windows::Win32::Storage::FileSystem::{
    FILE_ATTRIBUTE_REPARSE_POINT, FILE_FLAG_OPEN_REPARSE_POINT,
};

const MAX_BYTES: u64 = 2 * 1024 * 1024;

#[derive(Clone)]
struct ServiceLog {
    directory: PathBuf,
    lock: Arc<Mutex<()>>,
    limit: u64,
}

fn reject_redirect(path: &Path) -> io::Result<()> {
    if fs::symlink_metadata(path)?.file_attributes() & FILE_ATTRIBUTE_REPARSE_POINT.0 != 0 {
        return Err(io::Error::other("redirected service log path"));
    }
    Ok(())
}

impl ServiceLog {
    fn new(directory: PathBuf) -> Self {
        Self {
            directory,
            lock: Arc::default(),
            limit: MAX_BYTES,
        }
    }

    fn append(&self, message: &str) -> io::Result<()> {
        let clean = redact_log(message).replace('\0', "\u{fffd}");
        let _guard = self.lock.lock().unwrap_or_else(|e| e.into_inner());
        let dir = &self.directory;
        fs::create_dir_all(dir)?;
        reject_redirect(dir)?;
        let path = dir.join("service.log");
        let bytes = if clean.len() as u64 > self.limit {
            b"[oversized log event omitted]\n".as_slice()
        } else {
            clean.as_bytes()
        };
        if path.try_exists()? {
            reject_redirect(&path)?;
            if path.metadata()?.len().saturating_add(bytes.len() as u64) > self.limit {
                fs::rename(&path, dir.join("service.log.1"))?;
            }
        }
        let mut file = OpenOptions::new()
            .create(true)
            .append(true)
            .custom_flags(FILE_FLAG_OPEN_REPARSE_POINT.0)
            .open(&path)?;
        file.write_all(bytes)
    }
}

impl Write for ServiceLog {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        // Logging is best effort. Retry on the next record if ProgramData was unavailable.
        let _ = self.append(&String::from_utf8_lossy(buf));
        Ok(buf.len())
    }

    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

pub(super) fn init(console: bool) -> tracing_appender::non_blocking::WorkerGuard {
    let log = ServiceLog::new(buster_core::assets::service_data_dir().join("logs"));
    let previous = std::panic::take_hook();
    let panic_log = log.clone();
    std::panic::set_hook(Box::new(move |info| {
        // The tracing worker may not run again after an unhandled panic.
        let _ = panic_log.append(&format!(
            "{} ERROR [panic] {info}\n",
            Utc::now().to_rfc3339()
        ));
        previous(info);
    }));
    let (writer, guard) = tracing_appender::non_blocking(log);
    use tracing_subscriber::fmt::writer::MakeWriterExt;
    tracing_subscriber::fmt()
        .with_env_filter("info")
        .with_ansi(false)
        .with_writer(writer.and(std::io::stdout.with_filter(move |_| console)))
        .init();
    guard
}

fn read_crash(path: &Path) -> Option<LogLine> {
    reject_redirect(path).ok()?;
    let mut text = String::new();
    File::open(path)
        .ok()?
        .take(MAX_BYTES)
        .read_to_string(&mut text)
        .ok()?;
    text.lines().rev().find_map(|line| {
        let (prefix, reason) = line.split_once(": [watchdog] ")?;
        if reason.len() > 256
            || !prefix.ends_with("buster_service")
            || !reason.contains(" exited unexpectedly with code ")
        {
            return None;
        }
        let timestamp = prefix.split_whitespace().next()?.parse().ok()?;
        let mut entry = LogLine::new(
            format!("[watchdog] {}", redact_log(reason)),
            LogStream::Stderr,
            LogLevel::Error,
        );
        entry.timestamp = timestamp;
        Some(entry)
    })
}

pub(super) fn last_crash(directory: &Path) -> Option<LogLine> {
    reject_redirect(directory).ok()?;
    ["service.log", "service.log.1"]
        .iter()
        .find_map(|name| read_crash(&directory.join(name)))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bounded_backup_recovers_crash_and_redacts_secrets() -> io::Result<()> {
        let dir = std::env::temp_dir().join(format!(
            "buster-rotation-{}-{}",
            std::process::id(),
            Utc::now().timestamp_micros()
        ));
        let mut log = ServiceLog::new(dir.clone());
        log.limit = 200;
        log.write_all(&[b'a'; 190])?;
        log.write_all(b"2026-12-27T10:20:40Z ERROR buster_service: [watchdog] xray.exe (pid=123) exited unexpectedly with code 2 (0x00000002)\n")?;
        log.write_all(&[b'b'; 100])?;
        log.write_all(b"password=CANARY shortId=CANARY privateKey=CANARY\n")?;
        assert_eq!(fs::read_dir(&dir)?.count(), 2);
        for entry in fs::read_dir(&dir)? {
            let text = fs::read_to_string(entry?.path())?;
            assert!(text.len() <= 200 && !text.contains("CANARY"));
        }
        let crash = last_crash(&dir).unwrap();
        assert!(crash.text.contains("xray.exe (pid=123)") && crash.text.contains("0x00000002"));
        fs::remove_dir_all(dir)
    }

    #[test]
    fn formatted_tracing_record_can_be_restored_on_restart() -> io::Result<()> {
        let dir = std::env::temp_dir().join(format!(
            "buster-trace-{}-{}",
            std::process::id(),
            Utc::now().timestamp_micros()
        ));
        let (writer, guard) = tracing_appender::non_blocking(ServiceLog::new(dir.clone()));
        let subscriber = tracing_subscriber::fmt()
            .with_ansi(false)
            .with_writer(writer)
            .finish();
        let reason =
            "[watchdog] sing-box.exe (pid=123) exited unexpectedly with code -1 (0xFFFFFFFF)";
        tracing::subscriber::with_default(subscriber, || {
            tracing::error!(target: "buster_service", "{reason}");
            tracing::info!("restarted");
        });
        drop(guard);
        assert_eq!(last_crash(&dir).unwrap().text, reason);
        fs::remove_dir_all(dir)
    }

    #[test]
    fn failed_open_does_not_stop_writer() -> io::Result<()> {
        let path = std::env::temp_dir().join(format!(
            "buster-unavailable-{}-{}",
            std::process::id(),
            Utc::now().timestamp_micros()
        ));
        File::create_new(&path)?;
        let mut log = ServiceLog::new(path.clone());
        log.write_all(b"unavailable\n")?;
        fs::remove_file(&path)?;
        log.write_all(b"recovered\n")?;
        assert_eq!(fs::read_to_string(path.join("service.log"))?, "recovered\n");
        fs::remove_dir_all(path)
    }
}
