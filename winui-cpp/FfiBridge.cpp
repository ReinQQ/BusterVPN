#if defined(BUSTER_USE_PCH)
#include "pch.h"
#endif

#include "FfiBridge.h"

#include <windows.h>

namespace BusterVPN {

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8,
        0,
        utf8.data(),
        static_cast<int>(utf8.size()),
        nullptr,
        0
    );
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    const int converted = MultiByteToWideChar(
        CP_UTF8,
        0,
        utf8.data(),
        static_cast<int>(utf8.size()),
        out.data(),
        needed
    );
    if (converted <= 0) {
        return {};
    }
    return out;
}

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8,
        0,
        wide.data(),
        static_cast<int>(wide.size()),
        nullptr,
        0,
        nullptr,
        nullptr
    );
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    const int converted = WideCharToMultiByte(
        CP_UTF8,
        0,
        wide.data(),
        static_cast<int>(wide.size()),
        out.data(),
        needed,
        nullptr,
        nullptr
    );
    if (converted <= 0) {
        return {};
    }
    return out;
}

std::string FfiBridge::TakeStorageWarningsJson() {
    return FfiString(buster_take_storage_warnings_json()).to_string();
}

std::string FfiBridge::ExportDiagnosticsZipJson(const char* pathUtf8) {
    return FfiString(buster_export_diagnostics_zip_json(pathUtf8)).to_string();
}

std::string FfiBridge::RefreshDueSubscriptionsJson(bool forceAll) {
    return FfiString(buster_refresh_due_subscriptions_json(forceAll)).to_string();
}

std::string FfiBridge::GetFeatureCapabilitiesJson() {
    return FfiString(buster_get_feature_capabilities_json()).to_string();
}

std::string FfiBridge::LoadProfilesJson() {
    FfiString res(buster_load_profiles_json());
    return res.to_string();
}

std::string FfiBridge::SaveProfilesJson(const std::string& profilesJson) {
    FfiString res(buster_save_profiles_json(profilesJson.c_str()));
    return res.to_string();
}

std::string FfiBridge::LoadSettingsJson() {
    FfiString res(buster_load_settings_json());
    return res.to_string();
}

std::string FfiBridge::SaveSettingsJson(const std::string& settingsJson, bool tunnelBusy) {
    FfiString res(buster_save_settings_json(settingsJson.c_str(), tunnelBusy));
    return res.to_string();
}

std::string FfiBridge::ParseShareLinkJson(const std::string& link) {
    FfiString res(buster_parse_share_link_json(link.c_str()));
    return res.to_string();
}

std::string FfiBridge::BuildConnectParamsJson(
    const std::string& profileId,
    bool tunEnabled,
    bool sysProxy,
    bool killSwitch
) {
    FfiString res(buster_build_connect_params_json(
        profileId.c_str(),
        tunEnabled,
        sysProxy,
        killSwitch
    ));
    return res.to_string();
}

int32_t FfiBridge::EnableWinInetProxy(uint16_t httpPort, uint16_t socksPort) {
    return buster_wininet_proxy_enable(httpPort, socksPort);
}

int32_t FfiBridge::DisableWinInetProxy() {
    return buster_wininet_proxy_disable();
}

std::string FfiBridge::CheckUpdateJson() {
    FfiString res(buster_check_update_json());
    return res.to_string();
}

std::string FfiBridge::PrepareNativeUpdateJson(const std::string& snapshot) {
    FfiString res(buster_prepare_native_update_json(snapshot.c_str()));
    return res.to_string();
}

std::string FfiBridge::DownloadUpdateJson(const std::string& targetDir) {
    FfiString res(buster_download_update_json(targetDir.c_str()));
    return res.to_string();
}

std::string FfiBridge::ExtractUpdateJson(const std::string& zipPath, const std::string& stagingDir) {
    FfiString res(buster_extract_update_json(zipPath.c_str(), stagingDir.c_str()));
    return res.to_string();
}

std::string FfiBridge::VerifyCoresJson(const std::string& coresDir) {
    FfiString res(buster_verify_cores_json(coresDir.c_str()));
    return res.to_string();
}

std::string FfiBridge::UpdateCoresJson(const std::string& coresDir) {
    FfiString res(buster_update_cores_json(coresDir.c_str()));
    return res.to_string();
}

std::string FfiBridge::FetchIpInfoJson(uint16_t httpPort) {
    FfiString res(buster_fetch_ip_info_json(httpPort));
    return res.to_string();
}

std::string FfiBridge::FuzzySearchProfilesJson(const std::string& query) {
    FfiString res(buster_fuzzy_search_profiles(query.c_str()));
    return res.to_string();
}

std::string FfiBridge::PingAllProfilesJson() {
    FfiString res(buster_ping_all_profiles_json());
    return res.to_string();
}

std::string FfiBridge::SmartConnectProfileJson() {
    FfiString res(buster_smart_connect_profile_json());
    return res.to_string();
}

std::string FfiBridge::ApplyRoutingPresetJson(const std::string& presetId) {
    FfiString res(buster_apply_routing_preset_json(presetId.c_str()));
    return res.to_string();
}

std::string FfiBridge::FetchDiagnosticsJson(uint16_t httpPort) {
    FfiString res(buster_fetch_diagnostics_json(httpPort));
    return res.to_string();
}

std::string FfiBridge::CheckConflictsJson(bool tunnelActive) {
    FfiString res(buster_check_conflicts_json(tunnelActive));
    return res.to_string();
}

std::string FfiBridge::MaintenanceActionJson(const std::string& action) {
    FfiString res(buster_maintenance_action_json(action.c_str()));
    return res.to_string();
}

std::string FfiBridge::PrepareTransitionUpdateJson(
    const std::string& stagingDir,
    const std::string& targetDir,
    uint32_t parentPid,
    bool cleanupWebView2
) {
    FfiString res(buster_prepare_transition_update_json(
        stagingDir.c_str(),
        targetDir.c_str(),
        parentPid,
        cleanupWebView2
    ));
    return res.to_string();
}

std::string FfiBridge::ImportShareLinkJson(const std::string& link) {
    FfiString res(buster_import_share_link_json(link.c_str()));
    return res.to_string();
}

std::string FfiBridge::DeleteProfileJson(const std::string& profileId) {
    FfiString res(buster_delete_profile_json(profileId.c_str()));
    return res.to_string();
}

std::string FfiBridge::ToggleFavoriteProfileJson(const std::string& profileId) {
    FfiString res(buster_toggle_favorite_profile_json(profileId.c_str()));
    return res.to_string();
}

std::string FfiBridge::LoadSubscriptionsJson() {
    FfiString res(buster_load_subscriptions_json());
    return res.to_string();
}

std::string FfiBridge::AddSubscriptionJson(const std::string& url, const std::string& name) {
    FfiString res(buster_add_subscription_json(url.c_str(), name.c_str()));
    return res.to_string();
}

std::string FfiBridge::UpdateSubscriptionJson(const std::string& subId) {
    FfiString res(buster_update_subscription_json(subId.c_str()));
    return res.to_string();
}

std::string FfiBridge::DeleteSubscriptionJson(const std::string& subId) {
    FfiString res(buster_delete_subscription_json(subId.c_str()));
    return res.to_string();
}

std::string FfiBridge::ListRunningProcessesJson() {
    FfiString res(buster_list_running_processes_json());
    return res.to_string();
}

} // namespace BusterVPN
