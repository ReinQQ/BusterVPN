use anyhow::Result;
use buster_core::models::AppSettings;
use serde::Serialize;
use std::{
    path::{Path, PathBuf},
    sync::Mutex,
};

#[derive(Debug, Serialize)]
pub struct StorageWarning {
    pub message: String,
    pub backup_path: PathBuf,
}

static WARNINGS: Mutex<Vec<StorageWarning>> = Mutex::new(Vec::new());

pub fn take_storage_warnings() -> Vec<StorageWarning> {
    std::mem::take(&mut *WARNINGS.lock().unwrap_or_else(|e| e.into_inner()))
}

pub struct SettingsStore {
    path: PathBuf,
}

fn read_settings(path: &Path) -> Result<AppSettings> {
    let Some(bytes) = super::read_optional(path)? else {
        return Ok(AppSettings::default());
    };
    match serde_json::from_slice(&bytes) {
        Ok(value) => Ok(value),
        Err(e) => {
            let backup_path = super::archive(path, "corrupted")?;
            let message = format!(
                "Invalid settings.json at line {}, column {}. Defaults restored.",
                e.line(),
                e.column()
            );
            tracing::warn!("{message} Backup: {}", backup_path.display());
            WARNINGS
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .push(StorageWarning {
                    message,
                    backup_path,
                });
            Ok(AppSettings::default())
        }
    }
}

impl SettingsStore {
    pub fn new(path: PathBuf) -> Self {
        Self { path }
    }

    pub async fn load(&self) -> Result<AppSettings> {
        let path = self.path.clone();
        super::serialized(move || read_settings(&path)).await
    }

    pub async fn save(&self, settings: &AppSettings) -> Result<()> {
        let path = self.path.clone();
        let json = serde_json::to_vec_pretty(settings)?;
        super::serialized(move || {
            // Protect direct saves even when the caller skipped load().
            read_settings(&path)?;
            super::replace(&path, &json)
        })
        .await
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn test_settings_save_and_load() {
        let dir = std::env::temp_dir().join(format!("buster_test_settings_{}", std::process::id()));
        let _ = tokio::fs::remove_dir_all(&dir).await;
        let store = SettingsStore::new(dir.join("settings.json"));

        let settings = AppSettings {
            is_tun_enabled: true,
            kill_switch: true,
            ..Default::default()
        };

        store.save(&settings).await.expect("save settings");

        let loaded = store.load().await.expect("load settings");
        assert!(loaded.is_tun_enabled);
        assert!(loaded.kill_switch);

        let _ = tokio::fs::remove_dir_all(&dir).await;
    }
}
