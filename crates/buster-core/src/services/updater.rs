//! Core engine integrity verification and dual-channel auto-updater.

use anyhow::{bail, Context, Result};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::time::Duration;
use tracing::{info, warn};

pub const PRIMARY_MANIFEST_URL: &str = "https://vpn.buster.gripe/updates/manifest.json";
pub const FALLBACK_MANIFEST_URL: &str = "https://buster.gripe/updates/manifest.json";
pub const CURRENT_VERSION: &str = "2.3.1";

fn manifest_components(manifest: Option<&UpdateManifest>) -> impl Iterator<Item = &'static str> {
    let optional = manifest
        .filter(|m| parse_version_tuple(&m.version) >= parse_version_tuple(CURRENT_VERSION))
        .filter(|m| m.cores.contains_key(crate::assets::ADBLOCK_SRS))
        .map(|_| crate::assets::ADBLOCK_SRS);
    CORE_COMPONENTS.iter().copied().chain(optional)
}

pub const CORE_COMPONENTS: &[&str] = &[
    "sing-box.exe",
    "xray.exe",
    "wintun.dll",
    "geosite-ru.srs",
    "geoip-ru.srs",
];

pub const DEFAULT_GEOIP_RU_SRS_SHA256: &str =
    "e24dc7cc17aee4d935a2c9636bdc039845cbfc5d90022e6d51345dc81dcb8697";
pub const DEFAULT_GEOSITE_RU_SRS_SHA256: &str =
    "1e8a975a299059cbb79d0dd61af60b6e2fd5ff59223457a6b66797adcf49da3e";

fn bundled_hash(name: &str) -> Option<String> {
    match name {
        "geoip-ru.srs" => Some(DEFAULT_GEOIP_RU_SRS_SHA256.to_owned()),
        "geosite-ru.srs" => Some(DEFAULT_GEOSITE_RU_SRS_SHA256.to_owned()),
        _ => None,
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CoreManifestItem {
    pub url: String,
    pub sha256: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct UpdateManifest {
    pub version: String,
    #[serde(rename = "downloadUrl")]
    pub download_url: Option<String>,
    pub sha256: Option<String>,
    #[serde(rename = "releaseNotes")]
    pub release_notes: Option<String>,
    #[serde(default)]
    pub cores: HashMap<String, CoreManifestItem>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CoreStatusItem {
    pub name: String,
    pub present: bool,
    pub hash_matches: bool,
    pub current_hash: Option<String>,
    pub expected_hash: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CoresIntegrityReport {
    pub all_valid: bool,
    pub items: Vec<CoreStatusItem>,
    pub message: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ClientUpdateStatus {
    pub update_available: bool,
    pub current_version: String,
    pub latest_version: String,
    pub download_url: Option<String>,
    pub sha256: Option<String>,
    pub release_notes: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DownloadedUpdateInfo {
    pub version: String,
    pub download_url: String,
    pub sha256: String,
    pub zip_path: String,
}

pub struct UpdaterService {
    client: reqwest::Client,
    direct_client: reqwest::Client,
}

impl Default for UpdaterService {
    fn default() -> Self {
        Self::new()
    }
}

impl UpdaterService {
    fn build_http_client(no_proxy: bool) -> reqwest::Client {
        let mut builder = reqwest::Client::builder()
            .no_gzip()
            .no_brotli()
            .no_deflate()
            .connect_timeout(Duration::from_secs(10))
            .read_timeout(Duration::from_secs(30))
            .user_agent("BusterVPN-Updater/2.3.1");

        if no_proxy {
            builder = builder.no_proxy();
        }

        builder.build().unwrap_or_default()
    }

    pub fn new() -> Self {
        Self {
            client: Self::build_http_client(false),
            direct_client: Self::build_http_client(true),
        }
    }

    /// Fetches the manifest from primary URL with fallback to secondary.
    pub async fn fetch_manifest(&self) -> Result<UpdateManifest> {
        let urls = [PRIMARY_MANIFEST_URL, FALLBACK_MANIFEST_URL];
        let mut last_err = String::new();

        for url in urls {
            for (use_direct, http) in [(false, &self.client), (true, &self.direct_client)] {
                let res = http.get(url).timeout(Duration::from_secs(10)).send().await;
                match res {
                    Ok(resp) => {
                        let status = resp.status();
                        if !status.is_success() {
                            last_err = format!("{} returned HTTP {}", url, status);
                            warn!(
                                "Manifest fetch failed (direct={}): {}",
                                use_direct, last_err
                            );
                            continue;
                        }
                        match resp.json::<UpdateManifest>().await {
                            Ok(manifest) => return Ok(manifest),
                            Err(e) => {
                                last_err =
                                    format!("Failed to decode manifest JSON from {}: {}", url, e);
                                warn!(
                                    "Manifest decode failed (direct={}): {}",
                                    use_direct, last_err
                                );
                            }
                        }
                    }
                    Err(e) => {
                        last_err = format!("Request to {} failed: {}", url, e);
                    }
                }
            }
        }
        bail!(
            "Failed to fetch update manifest from both primary and fallback URLs: {}",
            last_err
        )
    }

    /// Downloads binary bytes across candidate URLs with a 3-attempt retry loop (500ms backoff)
    /// and a `.no_proxy()` direct client fallback on transient network or proxy errors.
    pub async fn download_bytes_with_retry(&self, urls: &[String], label: &str) -> Result<Vec<u8>> {
        const MAX_ATTEMPTS: usize = 3;
        let mut last_err = String::new();

        for attempt in 1..=MAX_ATTEMPTS {
            for url in urls {
                for (use_direct, http) in [(false, &self.client), (true, &self.direct_client)] {
                    match http.get(url).send().await {
                        Ok(resp) => {
                            let status = resp.status();
                            if !status.is_success() {
                                last_err = format!("{} returned HTTP {}", url, status);
                                warn!(
                                    "Download attempt {}/{} for {} (direct={}) got non-success status: {}",
                                    attempt, MAX_ATTEMPTS, label, use_direct, last_err
                                );
                                continue;
                            }

                            match resp.bytes().await {
                                Ok(bytes) => return Ok(bytes.to_vec()),
                                Err(e) => {
                                    last_err =
                                        format!("Error reading response body from {}: {}", url, e);
                                    warn!(
                                        "Download attempt {}/{} for {} (direct={}) failed: {}",
                                        attempt, MAX_ATTEMPTS, label, use_direct, last_err
                                    );
                                }
                            }
                        }
                        Err(e) => {
                            last_err = format!("Request to {} failed: {}", url, e);
                            warn!(
                                "Download attempt {}/{} for {} (direct={}) failed: {}",
                                attempt, MAX_ATTEMPTS, label, use_direct, last_err
                            );
                        }
                    }
                }
            }

            if attempt < MAX_ATTEMPTS {
                tokio::time::sleep(Duration::from_millis(500)).await;
            }
        }

        bail!(
            "Failed to download {} after {} attempts: {}",
            label,
            MAX_ATTEMPTS,
            last_err
        )
    }

    /// Downloads a single core component from primary or fallback mirror with retries.
    async fn download_core_component(&self, name: &str, target_url: &str) -> Result<Vec<u8>> {
        let urls = vec![
            target_url.to_string(),
            target_url.replace("https://vpn.buster.gripe/", "https://buster.gripe/"),
        ];
        self.download_bytes_with_retry(&urls, &format!("core component '{}'", name))
            .await
    }

    /// Computes the lowercase hex SHA-256 hash of a file.
    pub fn calculate_sha256(path: &Path) -> Result<String> {
        let mut file = std::fs::File::open(path)
            .with_context(|| format!("Failed to open file for hashing: {:?}", path))?;
        let mut hasher = Sha256::new();
        std::io::copy(&mut file, &mut hasher)
            .with_context(|| format!("Failed to compute SHA256 for {:?}", path))?;
        let hash = hasher.finalize();
        Ok(format!("{:x}", hash))
    }

    fn replace_asset(
        destination: &Path,
        write: impl FnOnce(&Path) -> std::io::Result<()>,
    ) -> Result<()> {
        let temp = destination.with_extension(format!("{}.tmp", uuid::Uuid::new_v4()));
        if let Err(e) = write(&temp).and_then(|_| std::fs::rename(&temp, destination)) {
            let _ = std::fs::remove_file(&temp);
            return Err(e).with_context(|| format!("Failed to install {}", destination.display()));
        }
        Ok(())
    }

    pub fn sync_asset(source: &Path, destination: &Path) -> Result<()> {
        if source == destination {
            return Ok(());
        }
        if let (Ok(src), Ok(dst)) = (
            Self::calculate_sha256(source),
            Self::calculate_sha256(destination),
        ) {
            if src == dst {
                return Ok(());
            }
        }
        Self::replace_asset(destination, |temp| std::fs::copy(source, temp).map(|_| ()))
            .with_context(|| {
                format!(
                    "Failed to sync {} to {}",
                    source.display(),
                    destination.display()
                )
            })
    }

    /// Verifies the presence and hashes of all 5 active core components (sing-box.exe, xray.exe, wintun.dll, geosite-ru.srs, geoip-ru.srs).
    pub async fn check_cores(
        &self,
        cores_dir: &Path,
        runtime_dir: Option<&Path>,
    ) -> Result<CoresIntegrityReport> {
        let manifest = self.fetch_manifest().await.ok();
        let manifest_is_current_or_newer = manifest.as_ref().is_some_and(|m| {
            parse_version_tuple(&m.version) >= parse_version_tuple(CURRENT_VERSION)
        });
        let mut items = Vec::new();
        let mut all_valid = true;

        for name in manifest_components(manifest.as_ref()) {
            let runtime_path = runtime_dir.map(|r| r.join(name));
            let cores_path = cores_dir.join(name);

            let (file_path, present) = if let Some(ref r_path) = runtime_path {
                if r_path.is_file() {
                    (r_path.clone(), true)
                } else if cores_path.is_file() {
                    Self::sync_asset(&cores_path, r_path)?;
                    (r_path.clone(), true)
                } else {
                    (r_path.clone(), false)
                }
            } else if cores_path.is_file() {
                (cores_path.clone(), true)
            } else {
                (cores_path.clone(), false)
            };

            let current_hash = if present {
                Self::calculate_sha256(&file_path).ok()
            } else {
                None
            };

            let bundled_default_hash = bundled_hash(name);

            // Only enforce remote manifest hashes when the remote manifest is for the current or newer version;
            // an older published manifest (e.g. 1.6.1 vs local 2.3.1) must never flag newer bundled SRS files as outdated.
            let expected_hash = if manifest_is_current_or_newer {
                manifest
                    .as_ref()
                    .and_then(|m| m.cores.get(name))
                    .map(|c| c.sha256.to_lowercase())
                    .or(bundled_default_hash.clone())
            } else {
                bundled_default_hash.clone()
            };

            let hash_matches = match (&current_hash, &expected_hash) {
                (Some(curr), Some(exp)) => {
                    curr.eq_ignore_ascii_case(exp)
                        || bundled_default_hash.as_deref().is_some_and(|def| {
                            curr.eq_ignore_ascii_case(def) && !manifest_is_current_or_newer
                        })
                }
                (Some(_), None) => true,
                _ => false,
            };

            if !present || !hash_matches {
                all_valid = false;
            }

            items.push(CoreStatusItem {
                name: name.to_string(),
                present,
                hash_matches,
                current_hash,
                expected_hash,
            });
        }

        let message = if all_valid {
            "Все исполняемые ядра и базы маршрутизации проверены и соответствуют манифесту"
                .to_string()
        } else {
            "Обнаружены отсутствующие или требующие обновления компоненты ядер".to_string()
        };

        Ok(CoresIntegrityReport {
            all_valid,
            items,
            message,
        })
    }

    /// Downloads and updates any missing or corrupted cores according to the manifest or fallback registry.
    pub async fn update_cores(
        &self,
        cores_dir: &Path,
        runtime_dir: Option<&Path>,
    ) -> Result<CoresIntegrityReport> {
        let manifest = self.fetch_manifest().await.ok();
        let manifest_is_current_or_newer = manifest.as_ref().is_some_and(|m| {
            parse_version_tuple(&m.version) >= parse_version_tuple(CURRENT_VERSION)
        });
        std::fs::create_dir_all(cores_dir)
            .with_context(|| format!("Create {}", cores_dir.display()))?;
        if let Some(r_dir) = runtime_dir {
            std::fs::create_dir_all(r_dir)
                .with_context(|| format!("Create {}", r_dir.display()))?;
        }

        let candidate_dirs = crate::assets::cores_search_dirs();
        for name in manifest_components(manifest.as_ref()) {
            let item = manifest.as_ref().and_then(|m| m.cores.get(name));
            let target_url = item
                .map(|c| c.url.clone())
                .unwrap_or_else(|| format!("https://vpn.buster.gripe/updates/cores/{name}"));
            let expected_hash = item
                .filter(|_| manifest_is_current_or_newer)
                .map(|c| c.sha256.to_lowercase())
                .or_else(|| bundled_hash(name));

            let dest_cores = cores_dir.join(name);
            let dest_runtime = runtime_dir.map(|r| r.join(name));

            let valid = |path: &Path| match &expected_hash {
                Some(hash) => {
                    Self::calculate_sha256(path).is_ok_and(|h| h.eq_ignore_ascii_case(hash))
                }
                None => path.metadata().is_ok_and(|m| m.is_file() && m.len() > 0),
            };
            // The installed copy wins when offline and there is no manifest hash.
            let local = std::iter::once(dest_cores.clone())
                .chain(dest_runtime.iter().cloned())
                .chain(candidate_dirs.iter().map(|dir| dir.join(name)))
                .find(|path| valid(path));
            if let Some(source) = local {
                Self::sync_asset(&source, &dest_cores)?;
                if let Some(path) = &dest_runtime {
                    Self::sync_asset(&source, path)?;
                }
            } else {
                info!("Downloading core component '{}' from {}", name, target_url);

                let bytes = self.download_core_component(name, &target_url).await?;

                if let Some(ref exp) = expected_hash {
                    let mut hasher = Sha256::new();
                    hasher.update(&bytes);
                    let downloaded_hash = format!("{:x}", hasher.finalize());
                    if !downloaded_hash.eq_ignore_ascii_case(exp) {
                        bail!(
                            "SHA-256 mismatch for downloaded core {}: expected {}, got {}",
                            name,
                            exp,
                            downloaded_hash
                        );
                    }
                }

                Self::replace_asset(&dest_cores, |temp| std::fs::write(temp, &bytes))?;
                if let Some(path) = &dest_runtime {
                    Self::sync_asset(&dest_cores, path)?;
                }

                info!("Successfully verified and installed component: {}", name);
            }
        }

        let legacy_files = [
            "hysteria.exe",
            "hysteria",
            "geoip.dat",
            "geosite.dat",
            "xray_config.json",
            "hysteria_config.yaml",
        ];
        for legacy in &legacy_files {
            let _ = std::fs::remove_file(cores_dir.join(legacy));
            if let Some(r_dir) = runtime_dir {
                let _ = std::fs::remove_file(r_dir.join(legacy));
            }
            let progdata = crate::assets::service_data_dir()
                .join("runtime")
                .join(legacy);
            let _ = std::fs::remove_file(progdata);
        }

        self.check_cores(cores_dir, runtime_dir).await
    }

    /// Compares current version with manifest and returns update info.
    pub async fn check_client_update(&self) -> Result<ClientUpdateStatus> {
        let manifest = self.fetch_manifest().await?;
        ClientUpdateStatus::from_manifest(manifest)
    }

    pub async fn download_client_update_to_dir(
        &self,
        target_dir: &Path,
        pin: &ClientUpdateStatus,
    ) -> Result<DownloadedUpdateInfo> {
        use tokio::io::AsyncWriteExt;
        anyhow::ensure!(
            pin.update_available
                && pin.current_version == CURRENT_VERSION
                && parse_version_tuple(&pin.latest_version) > parse_version_tuple(CURRENT_VERSION),
            "Stale update target"
        );
        let download_url = pin.download_url.as_deref().context("Missing downloadUrl")?;
        let expected = pin.sha256.as_deref().context("Missing SHA-256")?;
        anyhow::ensure!(
            expected.len() == 64 && expected.bytes().all(|b| b.is_ascii_hexdigit()),
            "Invalid SHA-256"
        );
        let url = reqwest::Url::parse(download_url)?;
        anyhow::ensure!(
            url.scheme() == "https" || (cfg!(test) && url.host_str() == Some("127.0.0.1")),
            "HTTPS update URL required"
        );
        std::fs::create_dir_all(target_dir)?;
        let tmp = target_dir.join("update.zip.tmp");
        let zip = target_dir.join("update.zip");
        // The FFI serializes preparations. Discard an interrupted previous transfer.
        if tmp.try_exists()? {
            std::fs::remove_file(&tmp)?;
        }
        let mut urls = vec![download_url.to_owned()];
        if let Some(path) = download_url.strip_prefix("https://vpn.buster.gripe/") {
            urls.push(format!("https://buster.gripe/{path}"));
        }
        let mut failure = None;
        for attempt in 0..3 {
            for url in &urls {
                for client in [&self.client, &self.direct_client] {
                    let file = tokio::fs::File::create_new(&tmp).await?;
                    let _cleanup = TemporaryZip(&tmp);
                    let stream = async {
                        let mut file = file;
                        let mut response = client
                            .get(url)
                            .timeout(Duration::from_secs(300))
                            .send()
                            .await?
                            .error_for_status()?;
                        let mut hash = Sha256::new();
                        while let Some(chunk) = response.chunk().await? {
                            file.write_all(&chunk).await?;
                            hash.update(&chunk);
                        }
                        file.flush().await?;
                        file.sync_all().await?;
                        Ok::<_, anyhow::Error>(format!("{:x}", hash.finalize()))
                    };
                    match stream.await {
                        Ok(sha256) => {
                            anyhow::ensure!(
                                sha256.eq_ignore_ascii_case(expected),
                                "Update ZIP SHA-256 mismatch"
                            );
                            std::fs::rename(&tmp, &zip)?;
                            return Ok(DownloadedUpdateInfo {
                                version: pin.latest_version.clone(),
                                download_url: download_url.into(),
                                sha256,
                                zip_path: zip.to_string_lossy().into_owned(),
                            });
                        }
                        Err(e) => failure = Some(e),
                    }
                }
            }
            if attempt < 2 {
                tokio::time::sleep(Duration::from_millis(500)).await;
            }
        }
        Err(failure.context("No update endpoint")?).context("Downloading pinned update")
    }
}

struct TemporaryZip<'a>(&'a Path);
impl Drop for TemporaryZip<'_> {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(self.0);
    }
}

impl ClientUpdateStatus {
    fn from_manifest(manifest: UpdateManifest) -> Result<Self> {
        let current = parse_version_tuple(CURRENT_VERSION).context("Invalid client version")?;
        let latest = parse_version_tuple(&manifest.version).context("Invalid manifest version")?;
        Ok(Self {
            update_available: latest > current,
            current_version: CURRENT_VERSION.into(),
            latest_version: manifest.version,
            download_url: manifest.download_url,
            sha256: manifest.sha256,
            release_notes: manifest.release_notes,
        })
    }
}

fn validate_archive_entry_path(entry: &str) -> Result<()> {
    let trimmed = entry.trim();
    if trimmed.is_empty() {
        return Ok(());
    }
    if trimmed.starts_with('/') || trimmed.starts_with('\\') {
        bail!("Unsafe absolute path in update archive: {}", trimmed);
    }
    let bytes = trimmed.as_bytes();
    if bytes.len() >= 2 && bytes[0].is_ascii_alphabetic() && bytes[1] == b':' {
        bail!("Unsafe drive-qualified path in update archive: {}", trimmed);
    }
    for segment in trimmed.split(['/', '\\']) {
        if segment.contains(':') || (segment != "." && segment.ends_with([' ', '.'])) {
            bail!("Unsafe path traversal in update archive: {}", trimmed);
        }
    }
    Ok(())
}

fn resolve_tar_executable() -> PathBuf {
    if let Ok(sys_root) = std::env::var("SystemRoot") {
        let candidate = PathBuf::from(sys_root).join("System32").join("tar.exe");
        if candidate.is_file() {
            return candidate;
        }
    }
    PathBuf::from("tar.exe")
}

/// Extracts an update ZIP archive into a clean `staging_dir` using built-in Windows `tar.exe`.
///
/// Validates archive entries against zip-slip/absolute paths before extraction, strips any
/// accidental user-data files at the staging root, and returns the effective staging root
/// containing `BusterVPN.exe` or `buster-app.exe`.
pub fn extract_update_zip(zip_path: &Path, staging_dir: &Path) -> Result<PathBuf> {
    if !zip_path.is_file() {
        bail!("Update archive not found: {:?}", zip_path);
    }

    if staging_dir.exists() {
        std::fs::remove_dir_all(staging_dir)
            .with_context(|| format!("Failed to clean stale staging dir {:?}", staging_dir))?;
    }
    std::fs::create_dir_all(staging_dir)
        .with_context(|| format!("Failed to create staging dir {:?}", staging_dir))?;

    let tar_exe = resolve_tar_executable();
    let mut list_cmd = std::process::Command::new(&tar_exe);
    list_cmd.arg("-tf").arg(zip_path);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        list_cmd.creation_flags(0x0800_0000);
    }
    let list_out = list_cmd
        .output()
        .with_context(|| format!("Failed to inspect update archive with {:?}", tar_exe))?;
    if !list_out.status.success() {
        let stderr = String::from_utf8_lossy(&list_out.stderr);
        let _ = std::fs::remove_dir_all(staging_dir);
        bail!("Failed to read update archive: {}", stderr.trim());
    }

    let listing = String::from_utf8_lossy(&list_out.stdout);
    let mut entry_count = 0usize;
    for line in listing.lines() {
        if !line.trim().is_empty() {
            if let Err(e) = validate_archive_entry_path(line) {
                let _ = std::fs::remove_dir_all(staging_dir);
                return Err(e);
            }
            entry_count += 1;
        }
    }
    if entry_count == 0 {
        let _ = std::fs::remove_dir_all(staging_dir);
        bail!("Update archive is empty: {:?}", zip_path);
    }

    // bsdtar lists file types in the first column. Refuse links and special files
    // before extraction, including links inside the single-root wrapper directory.
    let mut types = std::process::Command::new(&tar_exe);
    types.arg("-tvf").arg(zip_path);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        types.creation_flags(0x0800_0000);
    }
    let report = types.output()?;
    let listing = String::from_utf8_lossy(&report.stdout);
    anyhow::ensure!(
        report.status.success()
            && listing.lines().count() == entry_count
            && listing.lines().all(|line| line.starts_with(['-', 'd'])),
        "Archive must contain only regular files and directories"
    );

    let mut extract_cmd = std::process::Command::new(&tar_exe);
    extract_cmd
        .arg("-xf")
        .arg(zip_path)
        .arg("-C")
        .arg(staging_dir);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        extract_cmd.creation_flags(0x0800_0000);
    }
    let extract_out = extract_cmd
        .output()
        .with_context(|| format!("Failed to extract update archive with {:?}", tar_exe))?;
    if !extract_out.status.success() {
        let stderr = String::from_utf8_lossy(&extract_out.stderr);
        let _ = std::fs::remove_dir_all(staging_dir);
        bail!("Failed to extract update archive: {}", stderr.trim());
    }

    super::native_update::check_tree(staging_dir)?;
    let effective_root = if staging_dir.join("BusterVPN.exe").is_file()
        || staging_dir.join("buster-app.exe").is_file()
    {
        staging_dir.to_path_buf()
    } else {
        let subdirs: Vec<PathBuf> = std::fs::read_dir(staging_dir)
            .with_context(|| format!("Failed to inspect staging dir {:?}", staging_dir))?
            .filter_map(|e| e.ok().map(|entry| entry.path()))
            .filter(|p| p.is_dir())
            .collect();
        if subdirs.len() == 1
            && (subdirs[0].join("BusterVPN.exe").is_file()
                || subdirs[0].join("buster-app.exe").is_file())
        {
            subdirs[0].clone()
        } else {
            let _ = std::fs::remove_dir_all(staging_dir);
            bail!("Update archive does not contain BusterVPN.exe or buster-app.exe");
        }
    };

    // Never allow an update archive to overwrite local user data if accidentally bundled.
    for protected in ["settings.json", "profiles.dat", "subscriptions.dat"] {
        let _ = std::fs::remove_file(effective_root.join(protected));
    }

    Ok(effective_root)
}

/// Generates the safe transition `update.bat` script for `1.6.1 -> 2.0.0+` upgrades.
///
/// Safety guarantees:
/// - Waits cleanly for the parent PID before falling back to `taskkill /F`.
/// - Stops `BusterVPNService` only when `buster-service.exe` is staged, waits for it to stop, then restarts it.
/// - Preserves `buster-app.exe` entry-point compatibility alongside `BusterVPN.exe`.
/// - Aborts cleanup if `xcopy` fails (`errorlevel 1`).
/// - Never touches `profiles.dat`, `subscriptions.dat`, `settings.json`, or `xray.exe`.
pub fn generate_transition_update_bat(
    parent_pid: u32,
    staging_dir: &Path,
    target_dir: &Path,
    launch_exe: &Path,
    cleanup_webview2: bool,
) -> String {
    let webview_cleanup = if cleanup_webview2 {
        "rd /s /q \"%LOCALAPPDATA%\\BusterVPN\\EBWebView\" >nul 2>&1\r\n\
rd /s /q \"%LOCALAPPDATA%\\app.bustervpn.client\\EBWebView\" >nul 2>&1\r\n"
    } else {
        ""
    };

    let update_root = staging_dir
        .parent()
        .filter(|p| {
            p.file_name()
                .and_then(|n| n.to_str())
                .is_some_and(|n| n.eq_ignore_ascii_case("BusterVPN_Update"))
        })
        .unwrap_or(staging_dir);

    format!(
        "@echo off\r\n\
chcp 65001 >nul\r\n\
setlocal enabledelayedexpansion\r\n\
set \"PARENT_PID=%~1\"\r\n\
if \"%PARENT_PID%\"==\"\" set \"PARENT_PID={pid}\"\r\n\
set \"SVC_STOPPED=0\"\r\n\
for /L %%i in (1,1,15) do (\r\n\
    tasklist /FI \"PID eq %PARENT_PID%\" /FO CSV /NH 2>nul | findstr /C:\",\\\"%PARENT_PID%\\\",\" >nul\r\n\
    if errorlevel 1 goto :pid_exited\r\n\
    timeout /t 1 /nobreak >nul\r\n\
)\r\n\
taskkill /F /PID %PARENT_PID% >nul 2>&1\r\n\
timeout /t 1 /nobreak >nul\r\n\
:pid_exited\r\n\
if exist \"{staging}\\buster-service.exe\" (\r\n\
    sc.exe query BusterVPNService >nul 2>&1\r\n\
    if not errorlevel 1 (\r\n\
        set \"SVC_STOPPED=1\"\r\n\
        sc.exe stop BusterVPNService >nul 2>&1\r\n\
        for /L %%i in (1,1,10) do (\r\n\
            sc.exe query BusterVPNService 2>nul | findstr /C:\"STOPPED\" >nul\r\n\
            if not errorlevel 1 goto :svc_stopped\r\n\
            timeout /t 1 /nobreak >nul\r\n\
        )\r\n\
    )\r\n\
)\r\n\
:svc_stopped\r\n\
xcopy /y /e /i /q \"{staging}\\*\" \"{target}\\\" >nul\r\n\
if errorlevel 1 (\r\n\
    if \"%SVC_STOPPED%\"==\"1\" sc.exe start BusterVPNService >nul 2>&1\r\n\
    exit /b 1\r\n\
)\r\n\
if exist \"{target}\\BusterVPN.exe\" if not exist \"{staging}\\buster-app.exe\" (\r\n\
    copy /y \"{target}\\BusterVPN.exe\" \"{target}\\buster-app.exe\" >nul 2>&1\r\n\
)\r\n\
if exist \"{target}\\buster-app.exe\" if not exist \"{target}\\BusterVPN.exe\" (\r\n\
    copy /y \"{target}\\buster-app.exe\" \"{target}\\BusterVPN.exe\" >nul 2>&1\r\n\
)\r\n\
if \"%SVC_STOPPED%\"==\"1\" sc.exe start BusterVPNService >nul 2>&1\r\n\
del /f /q \"{target}\\cores\\hysteria.exe\" \"{target}\\cores\\geoip.dat\" \"{target}\\cores\\geosite.dat\" \"{target}\\cores\\hysteria_config.yaml\" >nul 2>&1\r\n\
del /f /q \"%LOCALAPPDATA%\\BusterVPN\\runtime\\hysteria.exe\" \"%LOCALAPPDATA%\\BusterVPN\\runtime\\geoip.dat\" \"%LOCALAPPDATA%\\BusterVPN\\runtime\\geosite.dat\" \"%LOCALAPPDATA%\\BusterVPN\\runtime\\hysteria_config.yaml\" >nul 2>&1\r\n\
del /f /q \"%PROGRAMDATA%\\BusterVPN\\runtime\\hysteria.exe\" \"%PROGRAMDATA%\\BusterVPN\\runtime\\geoip.dat\" \"%PROGRAMDATA%\\BusterVPN\\runtime\\geosite.dat\" \"%PROGRAMDATA%\\BusterVPN\\runtime\\hysteria_config.yaml\" >nul 2>&1\r\n\
{webview}\
if exist \"{exe}\" (\r\n\
    start \"\" /D \"{target}\" \"{exe}\"\r\n\
) else if exist \"{target}\\BusterVPN.exe\" (\r\n\
    start \"\" /D \"{target}\" \"{target}\\BusterVPN.exe\"\r\n\
) else (\r\n\
    start \"\" /D \"{target}\" \"{target}\\buster-app.exe\"\r\n\
)\r\n\
rd /s /q \"{staging}\" >nul 2>&1\r\n\
rd /s /q \"{update_root}\\staging\" >nul 2>&1\r\n\
del /f /q \"{update_root}\\update.zip\" >nul 2>&1\r\n\
(goto) 2>nul & del /f /q \"%~f0\" >nul 2>&1 & rd /s /q \"{update_root}\" >nul 2>&1\r\n",
        pid = parent_pid,
        staging = staging_dir.display(),
        target = target_dir.display(),
        exe = launch_exe.display(),
        webview = webview_cleanup,
        update_root = update_root.display(),
    )
}

fn parse_version_tuple(v: &str) -> Option<(u32, u32, u32)> {
    let clean = v.trim().trim_start_matches('v').split('-').next()?;
    let parts: Vec<&str> = clean.split('.').collect();
    if parts.len() >= 3 {
        let major = parts[0].parse().ok()?;
        let minor = parts[1].parse().ok()?;
        let patch = parts[2].parse().ok()?;
        Some((major, minor, patch))
    } else if parts.len() == 2 {
        let major = parts[0].parse().ok()?;
        let minor = parts[1].parse().ok()?;
        Some((major, minor, 0))
    } else if parts.len() == 1 {
        let major = parts[0].parse().ok()?;
        Some((major, 0, 0))
    } else {
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn adblock_is_only_in_current_manifests_that_list_it() {
        use crate::assets::ADBLOCK_SRS;
        let mut manifest: UpdateManifest =
            serde_json::from_value(serde_json::json!({"version":CURRENT_VERSION})).unwrap();
        assert_eq!(manifest_components(None).count(), 5);
        assert_eq!(manifest_components(Some(&manifest)).count(), 5);
        manifest.cores.insert(
            ADBLOCK_SRS.into(),
            CoreManifestItem {
                url: "https://example.org/ads".into(),
                sha256: "a".repeat(64),
            },
        );
        assert_eq!(
            manifest_components(Some(&manifest)).last(),
            Some(ADBLOCK_SRS)
        );
        manifest.version = "1.0".into();
        assert_eq!(manifest_components(Some(&manifest)).count(), 5);
    }

    #[test]
    fn test_core_components_list() {
        assert_eq!(CORE_COMPONENTS.len(), 5);
        assert!(CORE_COMPONENTS.contains(&"sing-box.exe"));
        assert!(CORE_COMPONENTS.contains(&"xray.exe"));
        assert!(CORE_COMPONENTS.contains(&"wintun.dll"));
        assert!(CORE_COMPONENTS.contains(&"geosite-ru.srs"));
        assert!(CORE_COMPONENTS.contains(&"geoip-ru.srs"));
    }

    #[test]
    fn manifest_pins_native_update_job_and_required_assets() -> Result<()> {
        use crate::services::native_update::{self, Job, REQUIRED};
        let manifest = serde_json::from_value(serde_json::json!({
            "version": "9.0.0", "downloadUrl": "https://example.org/client.zip",
            "sha256": "a".repeat(64)
        }))?;
        let pin = ClientUpdateStatus::from_manifest(manifest)?;
        assert!(pin.update_available);
        assert_eq!(
            pin.download_url.as_deref(),
            Some("https://example.org/client.zip")
        );
        assert_eq!(pin.sha256, Some("a".repeat(64)));
        let local = std::env::temp_dir().join(uuid::Uuid::new_v4().to_string());
        let staging = native_update::work_dir(&local).join("staging");
        let install = local.join("installed");
        std::fs::create_dir_all(&install)?;
        std::fs::create_dir_all(staging.join("cores"))?;
        std::fs::write(install.join("BusterVPN.exe"), b"old")?;
        for file in REQUIRED {
            std::fs::write(staging.join(file), b"client")?;
        }
        for file in CORE_COMPONENTS {
            std::fs::write(staging.join("cores").join(file), b"core")?;
        }
        let hashes = native_update::inventory(&staging)?;
        for required in [
            "buster-updater.exe",
            "buster-app.exe",
            "cores/geosite-ru.srs",
            "cores/geoip-ru.srs",
        ] {
            assert!(hashes.contains_key(Path::new(required)));
        }
        let job = Job {
            parent_pid: std::process::id(),
            source_version: pin.current_version,
            target_version: pin.latest_version,
            staging_dir: staging,
            install_dir: install,
            launch_exe_name: "BusterVPN.exe".into(),
            service_name: "BusterVPNService".into(),
            restart_service_if_running: true,
            log_path: native_update::logs(&local).join("updater.log"),
            result_path: native_update::logs(&local).join("last_update_result.json"),
            hashes,
        };
        let mut decoded: Job = serde_json::from_slice(&serde_json::to_vec(&job)?)?;
        decoded.validate(&local)?;
        decoded.launch_exe_name = "update.bat".into();
        assert!(decoded.validate(&local).is_err());
        std::fs::remove_dir_all(local)?;
        Ok(())
    }

    #[test]
    fn test_parse_version_tuple() {
        assert_eq!(parse_version_tuple("1.0.0"), Some((1, 0, 0)));
        assert_eq!(parse_version_tuple("v1.0.1-release"), Some((1, 0, 1)));
        assert_eq!(parse_version_tuple("0.1.5-beta"), Some((0, 1, 5)));
        assert_eq!(parse_version_tuple("1.3"), Some((1, 3, 0)));
        assert_eq!(parse_version_tuple("v1.3.0"), Some((1, 3, 0)));
    }

    #[test]
    fn test_current_version() {
        assert_eq!(CURRENT_VERSION, "2.3.1");
        assert_eq!(parse_version_tuple(CURRENT_VERSION), Some((2, 3, 1)));
        assert!(parse_version_tuple(CURRENT_VERSION) > parse_version_tuple("2.3"));
        assert!(parse_version_tuple(CURRENT_VERSION) > parse_version_tuple("2.2"));
    }

    #[test]
    fn test_manifest_endpoints() {
        assert_eq!(
            PRIMARY_MANIFEST_URL,
            "https://vpn.buster.gripe/updates/manifest.json"
        );
        assert_eq!(
            FALLBACK_MANIFEST_URL,
            "https://buster.gripe/updates/manifest.json"
        );
        assert!(parse_version_tuple("2.2") > parse_version_tuple("2.1"));
        assert_eq!(parse_version_tuple("2.2"), parse_version_tuple("2.2.0"));
        assert!(parse_version_tuple("2.2.1") > parse_version_tuple("2.2"));
        assert!(parse_version_tuple("2.3") > parse_version_tuple("2.2"));
        assert_eq!(parse_version_tuple("2.3"), parse_version_tuple("2.3.0"));
        assert!(parse_version_tuple("2.3.2") > parse_version_tuple(CURRENT_VERSION));
        assert!(parse_version_tuple("2.4") > parse_version_tuple(CURRENT_VERSION));
        assert!(parse_version_tuple("2.0.0") > parse_version_tuple("1.6.1"));
    }

    #[test]
    fn test_validate_archive_entry_path() {
        assert!(validate_archive_entry_path("BusterVPN.exe").is_ok());
        assert!(validate_archive_entry_path("cores/sing-box.exe").is_ok());
        assert!(validate_archive_entry_path("assets/icons/buster.ico").is_ok());
        assert!(validate_archive_entry_path("../evil.exe").is_err());
        assert!(validate_archive_entry_path("sub/../../evil.exe").is_err());
        assert!(validate_archive_entry_path(r"sub\..\..\evil.exe").is_err());
        assert!(validate_archive_entry_path("/etc/passwd").is_err());
        assert!(validate_archive_entry_path(r"\Windows\System32\cmd.exe").is_err());
        assert!(validate_archive_entry_path(r"C:\Temp\evil.exe").is_err());
    }

    #[cfg(windows)]
    #[test]
    fn test_extract_update_zip_strips_user_data_and_finds_exe() {
        let base = std::env::temp_dir().join(format!("buster_upd_test_{}", std::process::id()));
        let src = base.join("src");
        let staging = base.join("staging");
        let zip_path = base.join("update.zip");
        let _ = std::fs::remove_dir_all(&base);
        std::fs::create_dir_all(src.join("cores")).expect("create src cores");
        std::fs::write(src.join("BusterVPN.exe"), b"MZ-FAKE-EXE").expect("write exe");
        std::fs::write(src.join("settings.json"), b"{\"bad\":true}").expect("write settings");
        std::fs::write(src.join("profiles.dat"), b"bad").expect("write profiles");
        std::fs::write(src.join("subscriptions.dat"), b"bad").expect("write subs");
        std::fs::write(src.join("cores").join("sing-box.exe"), b"SB").expect("write core");

        let tar_exe = resolve_tar_executable();
        let status = std::process::Command::new(&tar_exe)
            .args(["-a", "-cf"])
            .arg(&zip_path)
            .arg("-C")
            .arg(&base)
            .arg("src")
            .status()
            .expect("create zip via bsdtar");
        assert!(status.success(), "bsdtar zip creation failed");

        let eff = extract_update_zip(&zip_path, &staging).expect("extract_update_zip");
        assert_eq!(eff, staging.join("src"));
        assert!(eff.join("BusterVPN.exe").is_file());
        assert!(eff.join("cores").join("sing-box.exe").is_file());
        assert!(
            !eff.join("settings.json").exists(),
            "settings.json must be stripped"
        );
        assert!(
            !eff.join("profiles.dat").exists(),
            "profiles.dat must be stripped"
        );
        assert!(
            !eff.join("subscriptions.dat").exists(),
            "subscriptions.dat must be stripped"
        );

        let _ = std::fs::remove_dir_all(&base);
    }

    #[tokio::test]
    async fn pinned_stream_keeps_previous_zip_on_mismatch() -> Result<()> {
        use tokio::io::{AsyncReadExt, AsyncWriteExt};
        let server = tokio::net::TcpListener::bind("127.0.0.1:0").await?;
        let addr = server.local_addr()?;
        let task = tokio::spawn(async move {
            for body in ["DATA", "FAIL"] {
                let (mut socket, _) = server.accept().await.unwrap();
                let mut buf = [0; 1024];
                let n = socket.read(&mut buf).await.unwrap();
                assert!(buf[..n].starts_with(b"GET /pinned.zip "));
                let response=format!("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n3\r\nZIP\r\n4\r\n{body}\r\n0\r\n\r\n");
                socket.write_all(response.as_bytes()).await.unwrap();
            }
        });
        let mut manifest = UpdateManifest {
            version: "2.3.2".into(),
            download_url: Some(format!("http://{addr}/pinned.zip")),
            sha256: Some(format!("{:x}", Sha256::digest(b"ZIPDATA"))),
            release_notes: None,
            cores: HashMap::new(),
        };
        let pin = ClientUpdateStatus::from_manifest(manifest.clone())?;
        manifest.version = "2.4".into();
        manifest.download_url = None;
        assert_ne!(pin.latest_version, manifest.version);
        let dir = std::env::temp_dir().join(uuid::Uuid::new_v4().to_string());
        std::fs::create_dir(&dir)?;
        let zip = dir.join("update.zip");
        std::fs::write(&zip, b"previous")?;
        let svc = UpdaterService {
            client: UpdaterService::build_http_client(true),
            ..Default::default()
        };
        let info = svc.download_client_update_to_dir(&dir, &pin).await?;
        assert_eq!(info.version, "2.3.2");
        assert_eq!(std::fs::read(&zip)?, b"ZIPDATA");
        let error = svc
            .download_client_update_to_dir(&dir, &pin)
            .await
            .unwrap_err();
        assert!(error.to_string().contains("SHA-256 mismatch"));
        assert!(!dir.join("update.zip.tmp").exists());
        assert_eq!(std::fs::read(zip)?, b"ZIPDATA");
        task.await?;
        std::fs::remove_dir_all(dir)?;
        Ok(())
    }

    #[tokio::test]
    async fn test_download_bytes_with_retry_recovers_and_reports_http_status() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        use std::sync::Arc;
        use tokio::io::{AsyncReadExt, AsyncWriteExt};
        use tokio::net::TcpListener;

        let listener = TcpListener::bind("127.0.0.1:0")
            .await
            .expect("bind mock server");
        let addr = listener.local_addr().expect("local addr");
        let counter = Arc::new(AtomicUsize::new(0));
        let counter_srv = counter.clone();

        let server_task = tokio::spawn(async move {
            loop {
                let Ok((mut socket, _)) = listener.accept().await else {
                    break;
                };
                let idx = counter_srv.fetch_add(1, Ordering::SeqCst);
                tokio::spawn(async move {
                    let mut buf = [0u8; 1024];
                    let _ = socket.read(&mut buf).await;
                    let resp = if idx < 4 {
                        b"HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".to_vec()
                    } else {
                        b"HTTP/1.1 200 OK\r\nContent-Length: 7\r\nConnection: close\r\n\r\nPAYLOAD"
                            .to_vec()
                    };
                    let _ = socket.write_all(&resp).await;
                });
            }
        });

        let svc = UpdaterService::new();
        let url = format!("http://{}/test.bin", addr);
        let bytes = svc
            .download_bytes_with_retry(std::slice::from_ref(&url), "test binary")
            .await
            .expect("should succeed on 3rd attempt");
        assert_eq!(bytes, b"PAYLOAD");
        assert_eq!(counter.load(Ordering::SeqCst), 5);

        let listener_err = TcpListener::bind("127.0.0.1:0")
            .await
            .expect("bind 404 server");
        let addr_err = listener_err.local_addr().expect("404 addr");
        let err_server = tokio::spawn(async move {
            loop {
                let Ok((mut socket, _)) = listener_err.accept().await else {
                    break;
                };
                tokio::spawn(async move {
                    let mut buf = [0u8; 1024];
                    let _ = socket.read(&mut buf).await;
                    let _ = socket
                        .write_all(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                        .await;
                });
            }
        });

        let url_404 = format!("http://{}/missing.bin", addr_err);
        let err = svc
            .download_bytes_with_retry(&[url_404], "missing binary")
            .await
            .expect_err("404 must fail after retries");
        assert!(err.to_string().contains("404"), "Unexpected error: {}", err);

        server_task.abort();
        err_server.abort();
    }
}
