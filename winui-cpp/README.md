# BusterVPN WinUI 3 (C++/WinRT) Unpackaged Client Skeleton

Targets **Windows 10 1809+ (build 17763)**, unpackaged (`WindowsPackageType = None`, `WindowsAppSDKSelfContained = true`), linking directly against `crates/buster-ffi/include/buster_ffi.h` and `target/release/buster_ffi.dll.lib`.

## Components

- `FfiBridge.h` / `FfiBridge.cpp`: RAII wrapper (`FfiString`) over `buster_ffi.dll` C ABI exports.
- `PipeClient.h` / `PipeClient.cpp`: Overlapped Win32 Named Pipe client (`\\.\pipe\BusterVPNService`) with strict bounded newline-delimited record reading (`kMaxIpcRecordBytes = 2 MiB`) and timeout/EOF/oversized handling.
- `App.xaml*` & `MainWindow.xaml*`: Minimal WinUI 3 UI that loads profiles via `buster_ffi.dll`, polls `GetStatus` every 1500 ms, locks TUN & System Proxy switches while the tunnel is active/transitioning, and invokes `ConnectTunnel` / `DisconnectTunnel`.
- `tests/pipe_client_smoke.cpp`: Standalone MSVC C++ test exercising `PipeClient` bounded framing, timeouts, EOF, and `buster_ffi.dll` roundtrip.

## Prerequisites

1. Build `buster_ffi.dll`:
   ```powershell
   cargo build --release -p buster-ffi
   ```
2. Restore NuGet packages (`Microsoft.WindowsAppSDK`, `Microsoft.Windows.CppWinRT`, `Microsoft.Windows.SDK.BuildTools`) into `winui-cpp/packages/` and build `BusterVPN.WinUI.sln` in Visual Studio / MSBuild (`x64`).
