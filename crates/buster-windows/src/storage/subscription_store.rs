use super::EncryptedStore;
use anyhow::Result;
use buster_core::models::SubscriptionRecord;
use std::path::PathBuf;

pub(super) const FORMAT: EncryptedStore = EncryptedStore {
    magic: b"BVPN2",
    purpose: "SubscriptionStore",
};

pub struct SubscriptionStore {
    path: PathBuf,
}

impl SubscriptionStore {
    pub fn new(path: PathBuf) -> Self {
        Self { path }
    }

    pub async fn load(&self) -> Result<Vec<SubscriptionRecord>> {
        FORMAT.load(self.path.clone()).await
    }

    pub async fn save(&self, records: &[SubscriptionRecord]) -> Result<()> {
        FORMAT.save(self.path.clone(), records).await
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn test_subscription_store_dpapi_save_and_load() {
        let dir = std::env::temp_dir().join(format!("buster_test_subs_{}", std::process::id()));
        let _ = tokio::fs::remove_dir_all(&dir).await;
        let store = SubscriptionStore::new(dir.join("subscriptions.dat"));

        let record =
            SubscriptionRecord::new("https://example.com/sub".to_string(), "My Sub".to_string());

        store
            .save(std::slice::from_ref(&record))
            .await
            .expect("save subscriptions");

        let loaded = store.load().await.expect("load subscriptions");
        assert_eq!(loaded.len(), 1);
        assert_eq!(loaded[0].url, "https://example.com/sub");
        assert_eq!(loaded[0].title, "My Sub");

        let _ = tokio::fs::remove_dir_all(&dir).await;
    }
}
