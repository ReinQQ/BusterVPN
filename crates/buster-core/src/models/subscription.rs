//! Subscription models, user info, and document structures.

use crate::models::{AppSettings, ServerProfile};
use base64::Engine;
use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum SubscriptionBodyFormat {
    Unknown,
    Base64,
    PlainText,
    Json,
    ClashYaml,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct SubscriptionUserInfo {
    #[serde(default, alias = "upload_bytes")]
    pub uploaded_bytes: i64,
    #[serde(default, alias = "download_bytes")]
    pub downloaded_bytes: i64,
    #[serde(default)]
    pub total_bytes: i64,
    pub expires_at_utc: Option<DateTime<Utc>>,
    #[serde(default, alias = "expire_unix")]
    pub expire_timestamp: Option<i64>,
}

impl SubscriptionUserInfo {
    pub fn remaining_bytes(&self) -> i64 {
        self.total_bytes
            .saturating_sub(self.uploaded_bytes.max(0))
            .saturating_sub(self.downloaded_bytes.max(0))
            .max(0)
    }

    pub fn expire_unix(&self) -> Option<i64> {
        self.expires_at_utc
            .map(|date| date.timestamp())
            .or_else(|| {
                let time = self.expire_timestamp.filter(|&time| time > 0)?;
                Some(if time > 100_000_000_000 {
                    time / 1000
                } else {
                    time
                })
            })
    }

    pub fn is_expired(&self, now: DateTime<Utc>) -> bool {
        self.expire_unix().is_some_and(|end| end <= now.timestamp())
    }

    /// Parses values from the `Subscription-Userinfo` HTTP header:
    /// e.g. "upload=1000; download=2000; total=10000000; expire=1700000000"
    pub fn parse(header_value: &str) -> Option<Self> {
        let mut upload = None;
        let mut download = None;
        let mut total = None;
        let mut expire = None;

        for pair in header_value.split(';') {
            if let Some((key, val)) = pair.split_once('=') {
                let key = key.trim().to_lowercase();
                let val_str = val.trim();
                if let Ok(v) = val_str.parse::<i64>() {
                    match key.as_str() {
                        "upload" => upload = Some(v),
                        "download" => download = Some(v),
                        "total" => total = Some(v),
                        "expire" => expire = Some(v),
                        _ => {}
                    }
                }
            }
        }

        if upload.is_none() && download.is_none() && total.is_none() && expire.is_none() {
            return None;
        }

        let expire_timestamp = expire.filter(|&e| e > 0);
        let expires_at_utc = expire_timestamp.and_then(|e| {
            let secs = if e > 100_000_000_000 { e / 1000 } else { e };
            DateTime::from_timestamp(secs, 0)
        });

        Some(Self {
            uploaded_bytes: upload.unwrap_or(0).max(0),
            downloaded_bytes: download.unwrap_or(0).max(0),
            total_bytes: total.unwrap_or(0).max(0),
            expires_at_utc,
            expire_timestamp,
        })
    }
}

/// Decodes subscription title if prefixed with `base64:` (case-insensitive).
pub fn decode_subscription_title(raw: &str) -> String {
    let trimmed = raw.trim();
    if let Some(b64_part) = trimmed
        .strip_prefix("base64:")
        .or_else(|| trimmed.strip_prefix("BASE64:"))
    {
        let b64_clean: String = b64_part.chars().filter(|c| !c.is_whitespace()).collect();
        let decoded = base64::engine::general_purpose::STANDARD
            .decode(&b64_clean)
            .or_else(|_| base64::engine::general_purpose::STANDARD_NO_PAD.decode(&b64_clean))
            .or_else(|_| base64::engine::general_purpose::URL_SAFE.decode(&b64_clean))
            .or_else(|_| base64::engine::general_purpose::URL_SAFE_NO_PAD.decode(&b64_clean));

        if let Ok(bytes) = decoded {
            if let Ok(decoded_str) = String::from_utf8(bytes) {
                let s = decoded_str.trim();
                if !s.is_empty() {
                    return s.to_string();
                }
            }
        }
    }
    trimmed.to_string()
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SubscriptionRecord {
    pub id: Uuid,
    pub url: String,
    pub title: String,
    pub group: String,
    pub node_count: usize,
    #[serde(default)]
    pub user_info: Option<SubscriptionUserInfo>,
    #[serde(default)]
    pub profile_update_interval_hours: Option<u32>,
    #[serde(default)]
    pub auto_update: bool,
    pub added_at_utc: DateTime<Utc>,
    pub updated_at_utc: DateTime<Utc>,
    pub last_error: Option<String>,
}

impl SubscriptionRecord {
    pub fn is_due(&self, settings: &AppSettings, now: DateTime<Utc>, force_all: bool) -> bool {
        let hours = self
            .profile_update_interval_hours
            .unwrap_or(settings.subscription_update_interval_hours)
            .clamp(1, 168);
        force_all
            || (settings.auto_update_subscriptions
                && self.auto_update
                && now.signed_duration_since(self.updated_at_utc)
                    >= chrono::Duration::hours(i64::from(hours)))
    }

    pub fn new(url: String, title: String) -> Self {
        let clean_title = decode_subscription_title(&title);
        let group = clean_title.clone();
        Self {
            id: Uuid::new_v4(),
            url,
            title: clean_title,
            group,
            node_count: 0,
            user_info: None,
            profile_update_interval_hours: None,
            auto_update: true,
            added_at_utc: Utc::now(),
            updated_at_utc: Utc::now(),
            last_error: None,
        }
    }
}

#[derive(Debug, Clone)]
pub struct SubscriptionDocument {
    pub source_url: String,
    pub format: SubscriptionBodyFormat,
    pub title: Option<String>,
    pub profiles: Vec<ServerProfile>,
    pub user_info: Option<SubscriptionUserInfo>,
    pub profile_update_interval_hours: Option<u32>,
    pub warnings: Vec<String>,
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn userinfo_tolerates_missing_invalid_and_overflowing_values() {
        let info = SubscriptionUserInfo::parse(
            " ; ToTaL = 100 ; ; EXPIRE = 1700000000000; Download=20 ; UPload = 30;extra=1",
        )
        .unwrap();
        assert_eq!(info.remaining_bytes(), 50);
        assert_eq!(info.expire_unix(), Some(1700000000));
        assert!(info.is_expired(DateTime::from_timestamp(1700000000, 0).unwrap()));
        assert!(
            SubscriptionUserInfo::parse("upload=1=2; total=999999999999999999999;expire=x")
                .is_none()
        );
        let info =
            SubscriptionUserInfo::parse("upload=-2;download=9223372036854775807;expire=0").unwrap();
        assert_eq!(info.uploaded_bytes, 0);
        assert_eq!(info.remaining_bytes(), 0);
        assert!(!info.is_expired(Utc::now()));
        let high = SubscriptionUserInfo::parse(
            "total=100;download=9223372036854775807;upload=9223372036854775807",
        )
        .unwrap();
        assert_eq!(high.remaining_bytes(), 0);
    }

    #[test]
    fn legacy_record_and_due_boundaries() {
        let mut sub:SubscriptionRecord=serde_json::from_value(serde_json::json!({
            "id":Uuid::new_v4(),"title":"Old","url":"https://example.org","group":"Old","node_count":3,"auto_update":true,
            "added_at_utc":"2020-01-01T00:00:00Z","updated_at_utc":"2020-01-02T00:00:00Z",
            "user_info":{"upload_bytes":5,"download_bytes":7,"total_bytes":200,"expires_at_utc":"2020-01-03T00:00:00Z"}
        })).unwrap();
        assert_eq!(sub.user_info.as_ref().unwrap().remaining_bytes(), 188);
        assert_eq!(sub.profile_update_interval_hours, None);
        let mut settings = AppSettings::default();
        let now = sub.updated_at_utc + chrono::Duration::hours(24);
        assert!(!sub.is_due(&settings, now, false));
        assert!(sub.is_due(&settings, now, true));
        settings.auto_update_subscriptions = true;
        assert!(!sub.is_due(&settings, now - chrono::Duration::seconds(1), false));
        assert!(sub.is_due(&settings, now, false));
        sub.profile_update_interval_hours = Some(48);
        assert!(!sub.is_due(&settings, now, false));
        sub.profile_update_interval_hours = Some(1);
        assert!(sub.is_due(&settings, now, false));
        sub.auto_update = false;
        assert!(!sub.is_due(&settings, now, false));
        assert!(sub.is_due(&settings, now, true));
    }
}
