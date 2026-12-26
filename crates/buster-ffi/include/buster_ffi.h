#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#  ifdef BUSTER_FFI_EXPORTS
#    define BUSTER_FFI_API __declspec(dllexport)
#  else
#    define BUSTER_FFI_API __declspec(dllimport)
#  endif
#else
#  define BUSTER_FFI_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Releases a UTF-8 JSON string returned by any `buster_*_json` or `buster_fuzzy_search_profiles` function.
 * Safe to pass NULL.
 */
BUSTER_FFI_API void buster_free_string(char* ptr);

/**
 * Loads DPAPI-encrypted server profiles from `%LOCALAPPDATA%\BusterVPN\profiles.dat`.
 * Returns heap-allocated JSON: `{"ok":true,"data":[...]}` or `{"ok":false,"error":"..."}`.
 * Caller must free with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_load_profiles_json(void);

/**
 * Validates and persists server profiles (DPAPI-encrypted).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_save_profiles_json(const char* profiles_json);

/**
 * Loads `settings.json` with backward-compatible defaults.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_load_settings_json(void);

/**
 * Atomically persists `settings.json`.
 * When `tunnel_busy` is true, changes to `is_tun_enabled`, `is_system_proxy_enabled`,
 * or `last_routing_mode` are rejected with an explicit error.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_save_settings_json(const char* settings_json, bool tunnel_busy);

/**
 * Parses a share link into a `ServerProfile` JSON payload.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_parse_share_link_json(const char* link);

/**
 * Builds `ConnectTunnelParams` JSON plus allocated `http_port` and `socks_port`.
 * Passing `""` for `profile_id` selects favorite / last_profile_id / first profile.
 * Enforces zero-fallback for VLESS (`xray.exe` must exist in runtime dir).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_build_connect_params_json(
    const char* profile_id,
    bool tun_enabled,
    bool sys_proxy,
    bool kill_switch
);

/**
 * Enables HKCU WinINET system proxy in the current user session.
 * Returns 0 on success, negative error code on failure.
 */
BUSTER_FFI_API int32_t buster_wininet_proxy_enable(uint16_t http_port, uint16_t socks_port);

/**
 * Disables/restores HKCU WinINET system proxy in the current user session.
 * Returns 0 on success, negative error code on failure.
 */
BUSTER_FFI_API int32_t buster_wininet_proxy_disable(void);

/**
 * Checks update manifest (`https://vpn.buster.gripe/updates/manifest.json` with fallback).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_check_update_json(void);

/**
 * Prepares the checked snapshot (the data object returned by buster_check_update_json).
 * Returns runner_path, job_path and has_service. Free with buster_free_string.
 */
BUSTER_FFI_API char* buster_prepare_native_update_json(const char* snapshot);

/**
 * Legacy download using the last successful check in this process.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_download_update_json(const char* target_dir);

/**
 * Verifies core binaries and routing databases in `cores_dir`.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_verify_cores_json(const char* cores_dir);

/**
 * Downloads and verifies any missing or outdated core components (`sing-box.exe`, `xray.exe`,
 * `wintun.dll`, `geosite-ru.srs`, `geoip-ru.srs`) into `cores_dir` and `%LOCALAPPDATA%\BusterVPN\runtime`.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_update_cores_json(const char* cores_dir);

/**
 * Fetches public IP info. When `http_port > 0`, routes via `127.0.0.1:http_port`.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_fetch_ip_info_json(uint16_t http_port);

/**
 * Performs case-insensitive fuzzy search across server names, locations, protocols,
 * country codes, and RU/EN synonym dictionaries.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_fuzzy_search_profiles(const char* query);

/**
 * Measures TCP handshake latency across all saved profiles concurrently and persists results.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_ping_all_profiles_json(void);

/**
 * Selects the best profile for Smart Connect (lowest valid positive `last_latency_ms`).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_smart_connect_profile_json(void);

/**
 * Applies a quick routing preset (`"all_except_ru"`, `"all_traffic"`, `"selected_services"`)
 * without mutating TUN or System Proxy switches.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_apply_routing_preset_json(const char* preset_id);

/**
 * Runs concurrent IP, DNS leak, and WebRTC/STUN leak diagnostics.
 * When `http_port > 0`, queries IP through `127.0.0.1:http_port`.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_fetch_diagnostics_json(uint16_t http_port);

/**
 * Checks for conflicting processes (`tailscaled.exe`, `ag_dns.exe`), orphaned `BusterVPN_KS_*`
 * firewall rules (when `!tunnel_active`), and `BusterVPNService` SCM state.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_check_conflicts_json(bool tunnel_active);

/**
 * Runs a maintenance action: `"restart_service"`, `"flush_dns_wininet"`, or `"clean_killswitch_rules"`.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_maintenance_action_json(const char* action);

/**
 * Safely validates and extracts an update ZIP into `staging_dir` using built-in Windows `tar.exe`.
 * Returns JSON containing the effective `staging_dir`. Caller must free with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_extract_update_json(const char* zip_path, const char* staging_dir);

/**
 * Generates and writes a safe transition `update.bat` next to `staging_dir` for 1.6.1 -> 2.0.0+ upgrades.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_prepare_transition_update_json(
    const char* staging_dir,
    const char* target_dir,
    uint32_t parent_pid,
    bool cleanup_webview2
);

/**
 * Validates/parses single or multi-line VPN share links and saves them to `profiles.dat` (`BVPN1`).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_import_share_link_json(const char* link);

/**
 * Deletes a server profile by UUID from `profiles.dat` (`BVPN1`).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_delete_profile_json(const char* profile_id);

/**
 * Toggles `is_favorite` for a server profile in `profiles.dat` (`BVPN1`).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_toggle_favorite_profile_json(const char* profile_id);

/**
 * Loads DPAPI-encrypted subscriptions from `%LOCALAPPDATA%\BusterVPN\subscriptions.dat` (`BVPN2`).
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_load_subscriptions_json(void);

/**
 * Fetches a subscription URL off the UI thread, parses nodes + `Subscription-Userinfo`,
 * persists to `subscriptions.dat` and `profiles.dat`. `name` may be NULL or empty.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_add_subscription_json(const char* url, const char* name);

/**
 * Refreshes an existing subscription by UUID, updating nodes and `Subscription-Userinfo`.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_update_subscription_json(const char* sub_id);

/**
 * Deletes a subscription by UUID and removes all associated profiles.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_delete_subscription_json(const char* sub_id);

/**
 * Enumerates deduplicated active Windows user `.exe` processes off the UI thread.
 * Returns JSON array of `{"name": "...", "exe_name": "...", "path": "..."}`.
 * Caller must free returned string with `buster_free_string`.
 */
BUSTER_FFI_API char* buster_list_running_processes_json(void);

/** Drains pending storage warnings as a JSON array. Free with buster_free_string. */
BUSTER_FFI_API char* buster_take_storage_warnings_json(void);

/** Writes a sanitized ZIP. NULL selects a timestamped file in the user's logs folder.
 * Returns {ok,path,included,missing} or {ok:false,error}. Free with buster_free_string.
 */
BUSTER_FFI_API char* buster_export_diagnostics_zip_json(const char* output_path_or_null);

/** Run off the UI thread on each scheduler tick. force_all bypasses opt-in and intervals.
 * Returns {ok,checked,updated,skipped,failed} or {ok:false,error}. Free with buster_free_string.
 */
BUSTER_FFI_API char* buster_refresh_due_subscriptions_json(bool force_all);

/** Returns {adblock_ruleset_present,dns_presets} or {ok:false,error}. Free with buster_free_string. */
BUSTER_FFI_API char* buster_get_feature_capabilities_json(void);

#ifdef __cplusplus
}
#endif
