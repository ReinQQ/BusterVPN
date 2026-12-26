//! Installation and development asset search paths shared by client, CLI and service.
use std::{env, path::PathBuf};

pub const ADBLOCK_SRS: &str = "geosite-category-ads-all.srs";

fn install_dirs() -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    if let Ok(exe) = env::current_exe() {
        if let Some(parent) = exe.parent() {
            dirs.push(parent.to_owned());
        }
    }
    if let Some(program_files) = env::var_os("ProgramFiles") {
        dirs.push(PathBuf::from(program_files).join("BusterVPN"));
    }
    dirs
}

#[cfg(debug_assertions)]
fn workspace() -> PathBuf {
    let mut root = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    root.pop(); // buster-core
    root.pop(); // crates
    root
}

pub fn cores_search_dirs() -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    if let Some(path) = env::var_os("BUSTERVPN_CORES_DIR")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
    {
        dirs.push(path);
    }
    dirs.extend(install_dirs().into_iter().map(|dir| dir.join("cores")));
    #[cfg(debug_assertions)]
    dirs.push(workspace().join("cores"));
    dirs
}

pub fn find_service_executable() -> Option<PathBuf> {
    let dirs = install_dirs();
    #[cfg(debug_assertions)]
    let dirs = dirs.into_iter().chain([
        workspace().join("target/release"),
        workspace().join("target/debug"),
    ]);
    dirs.into_iter()
        .map(|dir| dir.join("buster-service.exe"))
        .find(|path| path.is_file())
}

pub fn service_data_dir() -> PathBuf {
    env::var_os("ProgramData")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from(r"C:\ProgramData"))
        .join("BusterVPN")
}
