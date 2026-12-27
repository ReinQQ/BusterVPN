<div align="center">

# BusterVPN

![Version](https://img.shields.io/badge/version-2.3.1-blue)
![Rust](https://img.shields.io/badge/Rust-2021%20Edition-orange?logo=rust)
![WinUI 3](https://img.shields.io/badge/WinUI%203-C%2B%2B%2FWinRT-0078D4?logo=windows)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%201809%2B%20%2F%2011%20(x64)-0078D6?logo=windows)
![License](https://img.shields.io/badge/License-MIT-green)

**Native WinUI 3 desktop VPN client and background process supervisor for Windows.**  
Built with C++/WinRT (Windows App SDK 1.6), a panic-safe Rust FFI bridge (`buster_ffi.dll`), and a privileged Windows Service (`buster-service.exe`). Powered by **Sing-box v1.14+** as the primary TUN, `.srs` routing, and multi-protocol engine, paired with an on-demand **Xray-core v26.11.9** local SOCKS5 sidecar for VLESS Reality post-quantum (`X25519MLKEM768`) handshakes.

</div>

## Architecture Overview (v2.3.1)

BusterVPN decouples user-session UI and WinINET proxy operations from privileged adapter, routing, and firewall management:

```
+------------------------------------------------------------------------+
| User Session (Unpackaged WinUI 3 C++/WinRT + Rust FFI Bridge)          |
|                                                                        |
|  +---------------------------+       +------------------------------+  |
|  |   BusterVPN.exe (WinUI 3) |       |          busterctl           |  |
|  |  Mica/Acrylic Search UI   |       |        CLI Utility           |  |
|  |   8 Themes · FFI Bridge   |       |  (status, connect, service)  |  |
|  +-------------+-------------+       +--------------+---------------+  |
|                | C ABI (`buster_ffi.dll`)           |                  |
|                v                                    |                  |
|  +---------------------------+                      |                  |
|  | crates/buster-ffi         |                      |                  |
|  | DPAPI Stores, Fuzzy Search|                      |                  |
|  | HKCU WinINET, Updater     |                      |                  |
|  +-------------+-------------+                      |                  |
+----------------|------------------------------------|------------------+
                 | Named Pipe IPC (bounded 2 MiB \n)  |
                 | (\\.\pipe\BusterVPNService)         |
+----------------v------------------------------------v------------------+
| Windows Service (Privileged / LocalSystem)                             |
|                                                                        |
|  +------------------------------------------------------------------+  |
|  |                        buster-service                            |  |
|  |  - Wintun virtual adapter lifecycle & /32 route pinning          |  |
|  |  - COM Windows Firewall Kill Switch (fail-closed policy)         |  |
|  |  - SafeJobObject supervision (KILL_ON_JOB_CLOSE)                 |  |
|  |  - Boot auto-connect tunnel (before user login)                  |  |
|  +---------------------------------+--------------------------------+  |
+------------------------------------|-----------------------------------+
                                     | Supervises (SafeJobObject)
+------------------------------------v-----------------------------------+
| Network Engine Layer (`cores/`)                                        |
|                                                                        |
|  +------------------------------------------------------------------+  |
|  |                    sing-box.exe (v1.14+)                         |  |
|  |  Primary TUN Engine, .srs Rule-Sets, DNS Hijacking,              |  |
|  |  Hysteria 2, TUIC v5, WireGuard, Trojan, SS, ShadowTLS, AnyTLS   |  |
|  +---------------------------------+--------------------------------+  |
|                                    | Detour on VLESS Reality (127.0.0.1:10810)
|                                    v                                   |
|  +------------------------------------------------------------------+  |
|  |                    xray.exe (v26.11.9)                           |  |
|  |  Local SOCKS5 Sidecar for Post-Quantum X25519MLKEM768 Reality   |  |
|  +------------------------------------------------------------------+  |
+------------------------------------------------------------------------+
```

1. **`winui-cpp` (`BusterVPN.exe` + `buster-app.exe` transition binary)**: Unpackaged WinUI 3 C++/WinRT popover inspired by Windows 11 Search. Supports native Mica/DesktopAcrylic backdrop fallback, taskbar-safe positioning, 8 Russian themes (including Light Mode «Единорог»), local `Inter` / `Unbounded` / `JetBrains Mono` typography, global `Alt+Shift+V` hotkey, tray icon, instant `ip`/`status`/`ping` quick commands, fuzzy RU/EN server search, Smart Connect, and UI lock on `TUN-режим` / `Системный прокси` whenever VPN is busy.
2. **`crates/buster-ffi` (`buster_ffi.dll`)**: Panic-safe C ABI (`std::panic::catch_unwind`, UTF-8 JSON payloads, `buster_free_string`) exposing DPAPI stores, fuzzy search, Smart Connect, routing presets, `build_connect_params`, HKCU WinINET proxy management, IP/DNS/WebRTC leak diagnostics, conflict detection, maintenance actions, core verification, and verified update staging ([updater contract](docs/UPDATER_TRANSITION.md)).
3. **`crates/buster-service` (`buster-service.exe`)**: Privileged Windows Service (`LocalSystem`) managing Wintun TUN adapters, `/32` physical bypass routes, COM Windows Firewall Kill Switch, `sync_runtime_assets`, and `SafeJobObject` supervision over bounded Named Pipe IPC.
4. **`crates/buster-ctl` (`busterctl.exe`)**: Lightweight CLI over Named Pipe IPC for headless automation and service management.
5. **`crates/buster-core` & `crates/buster-windows`**: Shared protocol parsers, Sing-box/Xray config builders, fuzzy search, DPAPI persistence, Win32 Job Objects, COM firewall, and bounded IPC framing.
6. **`crates/buster-updater` (`buster-updater.exe`)** performs native client replacement, SCM coordination, rollback and relaunch via the interactive desktop.

---

## Hybrid Engine & Operating Modes

- **Primary Engine (`sing-box.exe` + `wintun.dll` + `geosite-ru.srs` + `geoip-ru.srs`)**: Handles TUN routing, leak-free DNS hijacking, Hysteria 2, TUIC v5, WireGuard, ShadowTLS, AnyTLS, Trojan, Shadowsocks, and VMess.
- **Post-Quantum Sidecar (`xray.exe`)**: Enforced for all VLESS Reality profiles via localhost SOCKS5 detour (`127.0.0.1:10810`), with zero fallback.
- **Operating Modes & Toggle Lock**: TUN Mode, HKCU System Proxy (WinINET), Dual Mode, Process Split Tunneling, and Fail-Closed Kill Switch. Switching TUN or System Proxy is locked both in UI and FFI whenever a tunnel is `Connecting`, `Connected`, or `Disconnecting`.

---

## Building from Source

### Prerequisites
- Windows 10 (1809+, build 17763) or Windows 11 (x64)
- Rust toolchain (`x86_64-pc-windows-msvc`)
- Visual Studio C++ Build Tools (v145 / MSVC) + Windows SDK `10.0.26100.0`

### Build Steps

1. **Build Rust workspace libraries, service, native updater, CLI, and FFI DLL:**
   ```powershell
   cargo test --workspace
   cargo build --release --workspace
   ```

2. **Build WinUI 3 client (`Release | x64`):**
   ```powershell
   & "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\bin\MSBuild.exe" "winui-cpp\BusterVPN.WinUI.sln" /p:Configuration=Release /p:Platform=x64 /m
   ```

Release outputs:
- `winui-cpp\x64\Release\BusterVPN.exe` (with `buster-app.exe` copy, `buster_ffi.dll`, `resources.pri`, `assets\`, and WinAppSDK self-contained DLLs)
- `target\release\buster_ffi.dll`
- `target\release\buster-service.exe`
- `target\release\buster-updater.exe` (also copied into the WinUI output with the service, CLI and five required core files and the optional AdBlock rule set when present)
- `target\release\busterctl.exe`
- `cores\` (`sing-box.exe`, `xray.exe`, `wintun.dll`, `geosite-ru.srs`, `geoip-ru.srs`, optional `geosite-category-ads-all.srs`)

---

## Project Structure

```
BusterVPN/
├── Cargo.toml                       # Rust workspace manifest
├── assets/                          # Shared app icons, 58 app SVGs, 252 country flags, TTF fonts
├── cores/                           # Core network runtime binaries & .srs rule-sets
├── crates/
│   ├── buster-core/                 # Protocol models, parsers, config builders, fuzzy search, updater
│   ├── buster-windows/              # Win32 APIs: Named Pipe IPC, SCM, DPAPI, JobObject, routes, diagnostics
│   ├── buster-ffi/                  # C ABI DLL + header (crates/buster-ffi/include/buster_ffi.h)
│   ├── buster-service/              # Privileged Windows Service (buster-service.exe)
│   ├── buster-updater/              # Native GUI update runner and rollback tests
│   └── buster-ctl/                  # CLI management tool (busterctl.exe)
├── winui-cpp/                       # Native WinUI 3 C++/WinRT popover client & NSIS hooks
└── docs/
    ├── ARCHITECTURE.md              # Architectural specification and subsystem boundaries
    └── UPDATER_TRANSITION.md        # v2.2 native updates and older transition packages
```

## License

BusterVPN is licensed under the [MIT License](LICENSE). Third-party runtime components (`sing-box`, `Xray-core`, `Wintun`, `JetBrains Mono`, `Inter`, `Unbounded`) retain their respective upstream licenses.
