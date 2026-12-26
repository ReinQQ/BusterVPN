use super::EncryptedStore;
use anyhow::Result;
use buster_core::models::ServerProfile;
use std::path::PathBuf;

pub(super) const FORMAT: EncryptedStore = EncryptedStore {
    magic: b"BVPN1",
    purpose: "ProfileStore",
};

pub struct ProfileStore {
    path: PathBuf,
}

impl ProfileStore {
    pub fn new(path: PathBuf) -> Self {
        Self { path }
    }

    pub async fn load(&self) -> Result<Vec<ServerProfile>> {
        let mut records: Vec<ServerProfile> = FORMAT.load(self.path.clone()).await?;
        records.retain(|profile| profile.validate().is_ok());
        Ok(records)
    }

    pub async fn save(&self, records: &[ServerProfile]) -> Result<()> {
        FORMAT.save(self.path.clone(), records).await
    }

    pub fn path(&self) -> &std::path::Path {
        &self.path
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use buster_core::models::BackendKind;

    #[tokio::test]
    async fn test_profile_store_dpapi_save_and_load() {
        let dir = std::env::temp_dir().join(format!("buster_test_profiles_{}", std::process::id()));
        let _ = tokio::fs::remove_dir_all(&dir).await;
        let store = ProfileStore::new(dir.join("profiles.dat"));

        let mut profile = ServerProfile::new("Test Node", BackendKind::Xray, "example.com", 443);
        profile.raw_link = Some("vless://test@example.com:443?security=none#Test".to_string());

        store.save(&[profile.clone()]).await.expect("save profiles");

        let loaded = store.load().await.expect("load profiles");
        assert_eq!(loaded.len(), 1);
        assert_eq!(loaded[0].name, "Test Node");
        assert_eq!(loaded[0].port, 443);

        let _ = tokio::fs::remove_dir_all(&dir).await;
    }
}
