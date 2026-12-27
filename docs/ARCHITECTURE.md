# BusterVPN Architecture Specification

This document defines the architectural contract, subsystem boundaries, IPC communication protocols, process supervision model, and network recovery mechanisms of **BusterVPN v2.3.1**.

---

## 1. System Design Principles

BusterVPN separates unprivileged user-session presentation and WinINET proxy control from privileged adapter, routing, and firewall orchestration:

1. **Privilege Decoupling & Explicit IPC**: The WinUI 3 desktop client (`BusterVPN.exe` / `buster-app.exe` transition binary) and CLI (`busterctl.exe`) run in the user session and delegate privileged tunnel activation to `BusterVPNService` (`LocalSystem`) over Named Pipe `\\.\pipe\BusterVPNService`. User-session HKCU WinINET registry edits execute strictly via `buster_ffi.dll` in the interactive user session — never inside `LocalSystem`.
2. **Deterministic Process Containment**: Core processes (`sing-box.exe`, `xray.exe`) are spawned inside Win32 **Job Objects** configured with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`.
3. **Fail-Closed Network Safety**: Optional outbound Windows Firewall Kill Switch (`INetFwPolicy2`) defaults to block during tunnel activation with explicit allow rules for loopback, DHCP/local subnet, core binaries, and pinned `/32` server endpoints.
4. **Zero Route Looping & Toggle Lock**: Changing `TUN-режим` or `Системный прокси` is locked in both the WinUI 3 UI (`IsEnabled = false` while `Connecting` / `Connected` / `Disconnecting`) and Rust backend/FFI persistence guard (`validate_network_mode_change`) so active tunnels never race proxy/TUN state.
5. **Encrypted Storage at Rest**: Profile credentials (`BVPN1` `"ProfileStore"`) and subscriptions (`BVPN2`) are encrypted using Windows **DPAPI** (`CryptProtectData`); `settings.json` uses atomic temp-write + replace with backward-compatible `#[serde(default)]` deserialization.

---

## 2. Subsystem Architecture & Component Map

```mermaid
flowchart TB
    subgraph UserSpace ["User Session (Interactive Desktop / CLI)"]
        subgraph GUI ["winui-cpp (BusterVPN.exe / WinUI 3 C++/WinRT)"]
            UI["Windows 11 Search Popover UI<br/>(Mica/Acrylic, 8 Themes, Tray/Alt+Shift+V)"]
            PIPE_CLI["PipeClient (Bounded \n JSON Reader)"]
        end

        subgraph FFI ["crates/buster-ffi (buster_ffi.dll)"]
            ABI["Panic-Safe C ABI (36 Exports, buster_ffi.h)"]
            PROXY_MGR["HKCU WinINET Proxy Control"]
            STORES["DPAPI Stores, Fuzzy Search, Updater, Diagnostics"]
        end

        subgraph CLI ["crates/buster-ctl (busterctl.exe)"]
            CLI_CMD["CLI Subcommands (status, connect, disconnect, logs, service)"]
        end
    end

    subgraph ServiceSpace ["System Session (LocalSystem / SERVICE_WIN32_OWN_PROCESS)"]
        subgraph Service ["crates/buster-service (buster-service.exe)"]
            PIPE_SRV["Named Pipe IPC Server (Bounded 2 MiB Reader)"]
            SVC_CTX["ServiceContext & Watchdog"]
        end

        subgraph WinSubsystem ["crates/buster-windows (Privileged Infrastructure)"]
            JOB["SafeJobObject (KILL_ON_JOB_CLOSE)"]
            PROC["CoreProcessManager & sync_runtime_assets"]
            FW["FirewallKillSwitch (COM INetFwPolicy2)"]
            ROUTES["RouteManager (Wintun TUN, Gateway, /32 Pinning)"]
            DIAG["System Conflicts & Maintenance"]
        end
    end

    subgraph CoreSpace ["crates/buster-core (Agnostic Models, Parsers, Search)"]
        PARSERS["Protocol Parsers & Sing-box / Xray Builders"]
        SEARCH["Fuzzy Search, RU/EN Synonyms, Smart Connect, Presets"]
        SVC["Updater, Subscription, Latency, IP/Leak Diagnostics"]
    end

    subgraph Cores ["External Network Engines (cores/)"]
        SINGBOX["sing-box.exe (v1.14+) + wintun.dll + .srs"]
        XRAY_SIDECAR["xray.exe (v26.11.9) SOCKS5 Sidecar (127.0.0.1:10810)"]
    end

    UI --> ABI
    UI --> PIPE_CLI
    ABI --> PROXY_MGR
    ABI --> STORES
    ABI --> SEARCH
    ABI --> PARSERS
    ABI --> SVC

    PIPE_CLI -- "Named Pipe IPC" --> PIPE_SRV
    CLI_CMD -- "Named Pipe IPC" --> PIPE_SRV

    PIPE_SRV --> SVC_CTX
    SVC_CTX --> PROC
    SVC_CTX --> ROUTES
    SVC_CTX --> FW
    PROC --> JOB
    PROC --> SINGBOX
    PROC -. "VLESS Reality Sidecar" .-> XRAY_SIDECAR
```

---

## 3. Named Pipe IPC Framing & Safety Bounds

Communication utilizes newline-delimited JSON (`\n`) over `\\.\pipe\BusterVPNService`:
- **Strict Record Bound**: Both Rust (`buster_windows::ipc::read_bounded_line`) and C++ (`winui-cpp/PipeClient`) enforce `MAX_IPC_RECORD_BYTES` (`2 MiB`) **before** accumulating each line, rejecting oversized payloads cleanly with explicit errors, EOF handling, and timeouts.
- **Supported IPC Methods**: `Ping`, `GetStatus`, `ConnectTunnel`, `DisconnectTunnel`, `GetLogs` (bounded 400-line ring buffer on client), `SetAutoConnectOnBoot`, `GetServiceConfig`, `StopService`.

---

## 4. Hybrid Network Engine Architecture

- **Primary Engine (`sing-box.exe` v1.14+ + `wintun.dll`)**: Owns TUN (`BusterVPN_TUN`), compiled `.srs` rule-sets (`geosite-ru.srs`, `geoip-ru.srs`), leak-proof DNS hijacking, and native protocols (Hysteria 2, TUIC v5, WireGuard, ShadowTLS, AnyTLS, Trojan, Shadowsocks, VMess).
- **Post-Quantum VLESS Sidecar (`xray.exe`)**: VLESS Reality profiles launch `xray.exe` as a localhost SOCKS5 detour (`127.0.0.1:10810`). Building a VLESS config without a sidecar detour port returns an explicit error (zero fallback).
- **Runtime Asset Synchronization**: `buster_windows::sync_runtime_assets` syncs all 5 required runtime files (`sing-box.exe`, `xray.exe`, `wintun.dll`, `geosite-ru.srs`, `geoip-ru.srs`) while never deleting `xray.exe` and only purging obsolete legacy files (`hysteria.exe`, `geoip.dat`, `geosite.dat`, `hysteria_config.yaml`).

---

Asset discovery checks an absolute `BUSTERVPN_CORES_DIR` override, the executable's `cores` directory and the Program Files installation. Debug builds also search the workspace. Client and service runtime directories are separate.

## 5. Installation and native client updates in v2.3.1

`winui-cpp/BusterVPN-Setup.nsi` installs the WinUI 3 payload, registers the service and handles upgrades and removal. The default installation directory is `%LOCALAPPDATA%\Programs\BusterVPN`. Both `BusterVPN.exe` and the compatibility entry point `buster-app.exe` ship with the application.

WinUI passes the exact checked version, URL and SHA-256 through the FFI. The client verifies the streamed ZIP and stages both entry points, the service, CLI, FFI, native updater, PRI and five required core components. Both v2.3.1 packages also include a sixth file, `cores/geosite-category-ads-all.srs`, which enables AdBlock. After confirmed VPN disconnect and WinINET restoration, WinUI hands off to a temporary copy of `buster-updater.exe`. Directory write access and SCM rights independently determine elevation.

The runner waits for the client process, checks the payload inventory and controls the service through SCM. It backs up replaced files, verifies both entry points and restores the previous running state. Copy, verification and service-start errors initiate rollback. Elevated relaunch uses desktop Explorer. The [update contract](UPDATER_TRANSITION.md) describes the job, results and retained diagnostics.

The legacy transition export remains available to older clients.

## 6. User storage and diagnostics

When a core exits, the watchdog waits up to 500 ms for its output before stopping the sibling process. It records the executable name, PID, exit code and cleanup outcome. The optional `tunnel_error` field in `GetStatus` lets WinUI distinguish a process exit from a cleanup failure.

The service rotates `%ProgramData%\BusterVPN\logs\service.log` at 2 MiB and retains one backup, `service.log.1`. On startup it restores the latest available watchdog summary for `GetLogs`. The diagnostics ZIP includes both files when available, even if the service cannot answer IPC requests.

The interactive user's DPAPI stores are `profiles.dat` (BVPN1) and `subscriptions.dat` (BVPN2). On first load without a store, the client validates the legacy JSON, writes encrypted data and archives the original. Existing mirrors next to valid encrypted stores are archived too. The timestamped migration backups contain plaintext and must be treated as credentials.

Subscription mutations acquire the subscriptions lock before the profiles lock. A single blocking worker stages encrypted replacements and rollback data, then publishes each file by rename. If the second replacement fails, the first is restored. This handles write errors within the process. A power loss between renames still requires recovery.

An unreadable JSON structure in `settings.json` is moved to `settings.json.corrupted.<timestamp>.bak` before defaults are returned. The UI can drain warnings with `buster_take_storage_warnings_json()`.

`buster_export_diagnostics_zip_json(NULL)` writes a timestamped ZIP in the user's BusterVPN logs directory. A caller may supply a new file path. The export accepts only the listed logs, update result, settings, runtime configuration, service logs, conflicts and environment summary. It sanitizes content before writing. Unavailable inputs, malformed JSON and sources over 8 MiB are listed in `manifest.txt`. Service requests share a two-second window. Both new exports return owned strings for `buster_free_string`. Call the synchronous export off the WinUI thread.

## 7. Optional features and session status

The caller schedules `buster_refresh_due_subscriptions_json(false)` off the UI thread. Automatic updates default to off. A provider interval overrides the 24-hour default, bounded to 1–168 hours. A forced refresh ignores both intervals and opt-in flags. The fetch runs outside storage locks and the result is discarded if the record was removed or updated meanwhile.

`buster_get_feature_capabilities_json()` reports local AdBlock availability and supported `dns_preset` values. The legacy `dns_profile` stays inert. Custom DNS uses the first validated resolver for the tunnel. Windows receives only standalone IPv4 addresses, falling back to the v2.2 pair. The optional `geosite-category-ads-all.srs` is separate from the five required components.

`GetStatus` includes session bytes, rates in bytes per second and monotonic connection duration. The service samples the active `BusterVPN_TUN` once per second. Clients should hide rates when `telemetry_available` is false, including on older services and in proxy-only sessions.
