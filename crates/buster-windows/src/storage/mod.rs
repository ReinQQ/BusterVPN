pub mod profile_store;
pub mod settings_store;
pub mod subscription_store;

pub use profile_store::*;
pub use settings_store::*;
pub use subscription_store::*;

use anyhow::{Context, Result};
use buster_core::models::{ServerProfile, SubscriptionRecord};
use chrono::Utc;
use serde::{de::DeserializeOwned, Serialize};
use std::{
    fs,
    io::{self, Write},
    path::{Path, PathBuf},
    sync::Mutex,
};

static STORAGE_LOCK: Mutex<()> = Mutex::new(());

// Keep the lock and both replacements in one worker, even if the caller is cancelled.
async fn serialized<T: Send + 'static>(
    work: impl FnOnce() -> Result<T> + Send + 'static,
) -> Result<T> {
    tokio::task::spawn_blocking(move || {
        let _guard = STORAGE_LOCK
            .lock()
            .map_err(|_| anyhow::anyhow!("storage lock poisoned"))?;
        work()
    })
    .await?
}

fn read_optional(path: &Path) -> Result<Option<Vec<u8>>> {
    match fs::read(path) {
        Ok(bytes) => Ok(Some(bytes)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e).with_context(|| format!("read {}", path.display())),
    }
}

struct StagedFile(PathBuf);

impl StagedFile {
    fn write(path: &Path, bytes: &[u8]) -> Result<Self> {
        if let Some(dir) = path.parent() {
            fs::create_dir_all(dir)?;
        }
        static NEXT: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
        let id = NEXT.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let tmp = path.with_added_extension(format!(
            "{}-{}-{id}.tmp",
            std::process::id(),
            Utc::now().format("%s%f")
        ));
        let mut file =
            fs::File::create_new(&tmp).with_context(|| format!("stage {}", path.display()))?;
        let staged = Self(tmp);
        file.write_all(bytes)?;
        file.sync_all()?;
        Ok(staged)
    }

    fn commit(mut self, path: &Path) -> Result<()> {
        fs::rename(&self.0, path).with_context(|| format!("replace {}", path.display()))?;
        self.0.clear();
        Ok(())
    }

    fn restore(mut self, path: &Path) -> Result<()> {
        // Keep the encrypted recovery file if an external lock also blocks rollback.
        let backup = std::mem::take(&mut self.0);
        fs::rename(&backup, path)
            .with_context(|| format!("previous data retained in {}", backup.display()))
    }
}

impl Drop for StagedFile {
    fn drop(&mut self) {
        if !self.0.as_os_str().is_empty() {
            let _ = fs::remove_file(&self.0);
        }
    }
}

fn replace(path: &Path, bytes: &[u8]) -> Result<()> {
    StagedFile::write(path, bytes)?.commit(path)
}

fn archive(path: &Path, reason: &str) -> Result<PathBuf> {
    let timestamp = Utc::now().format("%Y%m%d-%H%M%S-%f");
    let backup = path.with_added_extension(format!("{reason}.{timestamp}.bak"));
    fs::rename(path, &backup).with_context(|| format!("archive {}", path.display()))?;
    Ok(backup)
}

#[derive(Clone, Copy)]
struct EncryptedStore {
    magic: &'static [u8],
    purpose: &'static str,
}

impl EncryptedStore {
    fn seal(self, json: &[u8]) -> Result<Vec<u8>> {
        let encrypted = crate::dpapi::protect(json, self.purpose)?;
        Ok([self.magic, &encrypted].concat())
    }

    fn decode<T: DeserializeOwned>(self, bytes: &[u8]) -> Result<Vec<T>> {
        let ciphertext = bytes
            .strip_prefix(self.magic)
            .context("invalid storage header")?;
        let json = crate::dpapi::unprotect(ciphertext, self.purpose)?;
        Ok(serde_json::from_slice(&json)?)
    }

    async fn load<T: DeserializeOwned + Send + 'static>(self, path: PathBuf) -> Result<Vec<T>> {
        serialized(move || {
            let legacy = path.with_extension("json");
            if let Some(bytes) = read_optional(&path)? {
                match self.decode(&bytes) {
                    Ok(records) => {
                        // Older releases also left a mirror next to a valid encrypted store.
                        if legacy.is_file() {
                            archive(&legacy, "migrated")?;
                        }
                        return Ok(records);
                    }
                    Err(e) => {
                        let backup = archive(&path, "quarantine")?;
                        tracing::warn!("Quarantined {}: {e}", backup.display());
                        return Ok(Vec::new());
                    }
                }
            }
            let Some(json) = read_optional(&legacy)? else {
                return Ok(Vec::new());
            };
            let records = serde_json::from_slice(&json).context("invalid legacy store")?;
            replace(&path, &self.seal(&json)?)?;
            archive(&legacy, "migrated")?;
            Ok(records)
        })
        .await
    }

    async fn save(self, path: PathBuf, records: &[impl Serialize]) -> Result<()> {
        let json = serde_json::to_vec(records)?;
        serialized(move || replace(&path, &self.seal(&json)?)).await
    }
}

/// Commit both encrypted stores, restoring the exact previous profile bytes on failure.
/// The FFI holds both mutation locks across the preceding read and edit as well.
pub async fn save_profiles_and_subscriptions(
    root: &Path,
    profiles: &[ServerProfile],
    subscriptions: &[SubscriptionRecord],
) -> Result<()> {
    let first = root.join("profiles.dat");
    let second = root.join("subscriptions.dat");
    let profiles = serde_json::to_vec(profiles)?;
    let subscriptions = serde_json::to_vec(subscriptions)?;
    serialized(move || {
        let profiles = profile_store::FORMAT.seal(&profiles)?;
        let subscriptions = subscription_store::FORMAT.seal(&subscriptions)?;
        let previous = read_optional(&first)?;
        // A failed atomic rename leaves the second snapshot in place.
        let _previous_subscriptions = read_optional(&second)?;
        // Reserve disk space for both replacements and rollback before publishing either.
        let restore = previous
            .as_deref()
            .map(|bytes| StagedFile::write(&first, bytes))
            .transpose()?;
        let next_subscriptions = StagedFile::write(&second, &subscriptions)?;
        replace(&first, &profiles)?;
        if let Err(error) = next_subscriptions.commit(&second) {
            let rollback = match restore {
                Some(old) => old.restore(&first),
                None => fs::remove_file(&first).map_err(Into::into),
            };
            rollback.with_context(|| format!("{error:#}; profile rollback failed"))?;
            return Err(error);
        }
        Ok(())
    })
    .await
}

#[cfg(test)]
mod tests {
    use super::*;
    use buster_core::models::BackendKind;
    use std::os::windows::fs::OpenOptionsExt;

    fn temp_dir(case: &str) -> Result<PathBuf> {
        let path = std::env::temp_dir().join(format!(
            "buster-{case}-{}-{}",
            std::process::id(),
            Utc::now().format("%s%f")
        ));
        fs::create_dir(&path)?;
        Ok(path)
    }

    #[tokio::test]
    async fn legacy_json_migrates_once_with_exact_backups() -> Result<()> {
        let root = temp_dir("migration")?;
        let profiles = ProfileStore::new(root.join("profiles.dat"));
        let subs = SubscriptionStore::new(root.join("subscriptions.dat"));
        let mut profile = ServerProfile::new("Secret Node", BackendKind::Xray, "example.org", 443);
        profile.raw_link = Some("vless://test@example.org:443".into());
        let sub = SubscriptionRecord::new("https://example.org/secret".into(), "Example".into());
        let inputs = [
            ("profiles", b"BVPN1", serde_json::to_vec_pretty(&[profile])?),
            (
                "subscriptions",
                b"BVPN2",
                serde_json::to_vec_pretty(&[sub])?,
            ),
        ];
        for (name, _, bytes) in &inputs {
            fs::write(root.join(format!("{name}.json")), bytes)?;
        }
        assert_eq!(profiles.load().await?[0].name, "Secret Node");
        assert_eq!(subs.load().await?[0].title, "Example");
        assert_eq!(profiles.load().await?.len(), 1);
        assert_eq!(subs.load().await?.len(), 1);
        profiles.save(&[]).await?;
        subs.save(&[]).await?;
        for (name, magic, bytes) in inputs {
            assert!(fs::read(root.join(format!("{name}.dat")))?.starts_with(magic));
            assert!(!root.join(format!("{name}.json")).exists());
            let backup = fs::read_dir(&root)?
                .flatten()
                .find(|f| {
                    f.file_name()
                        .to_string_lossy()
                        .starts_with(&format!("{name}.json.migrated."))
                })
                .context("missing backup")?;
            assert_eq!(fs::read(backup.path())?, bytes);
        }
        assert_eq!(fs::read_dir(&root)?.count(), 4);
        fs::remove_dir_all(root)?;
        Ok(())
    }

    #[tokio::test]
    async fn second_replace_failure_restores_exact_bytes_or_absence() -> Result<()> {
        let root = temp_dir("rollback")?;
        let first = root.join("profiles.dat");
        let second = root.join("subscriptions.dat");
        save_profiles_and_subscriptions(&root, &[], &[]).await?;
        let snapshot = fs::read(&second)?;
        // Allow reads for the snapshot but deny FILE_SHARE_DELETE for the rename.
        let lock = fs::OpenOptions::new()
            .read(true)
            .share_mode(1)
            .open(&second)?;
        for exists in [true, false] {
            if !exists {
                fs::remove_file(&first)?;
            }
            let previous = read_optional(&first)?;
            let error = save_profiles_and_subscriptions(&root, &[], &[])
                .await
                .unwrap_err();
            assert!(error.to_string().contains("subscriptions.dat"), "{error:#}");
            assert_eq!(read_optional(&first)?, previous);
            assert_eq!(fs::read(&second)?, snapshot);
        }
        drop(lock);
        assert_eq!(fs::read_dir(&root)?.count(), 1);
        fs::remove_dir_all(root)?;
        Ok(())
    }

    #[tokio::test]
    async fn corrupt_settings_are_preserved_and_warning_drains_once() -> Result<()> {
        let root = temp_dir("quarantine")?;
        let path = root.join("settings.json");
        let store = SettingsStore::new(path.clone());
        let broken = b"{broken";
        fs::write(&path, broken)?;
        assert_eq!(store.load().await?.language, "ru");
        assert!(!path.exists());
        store.save(&Default::default()).await?;
        let warnings = take_storage_warnings();
        assert_eq!(warnings.len(), 1);
        let backup = &warnings[0].backup_path;
        assert!(backup
            .file_name()
            .unwrap()
            .to_string_lossy()
            .starts_with("settings.json.corrupted."));
        assert_eq!(fs::read(backup)?, broken);
        assert!(take_storage_warnings().is_empty());
        fs::remove_dir_all(root)?;
        Ok(())
    }
}
