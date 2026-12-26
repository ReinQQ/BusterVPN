#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "buster_ffi.h"

namespace BusterVPN {

[[nodiscard]] std::wstring Utf8ToWide(std::string_view utf8);
[[nodiscard]] std::string WideToUtf8(std::wstring_view wide);

class FfiString final {
public:
    explicit FfiString(char* ptr = nullptr) noexcept : ptr_(ptr) {}
    ~FfiString() { reset(); }

    FfiString(const FfiString&) = delete;
    FfiString& operator=(const FfiString&) = delete;

    FfiString(FfiString&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    FfiString& operator=(FfiString&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    void reset() noexcept {
        if (ptr_ != nullptr) {
            buster_free_string(ptr_);
            ptr_ = nullptr;
        }
    }

    [[nodiscard]] const char* c_str() const noexcept { return ptr_; }
    [[nodiscard]] std::string to_string() const {
        return ptr_ != nullptr ? std::string(ptr_) : std::string();
    }
    [[nodiscard]] explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    char* ptr_;
};

class FfiBridge final {
public:
    static std::string TakeStorageWarningsJson();
    static std::string ExportDiagnosticsZipJson(const char* pathUtf8);
    static std::string RefreshDueSubscriptionsJson(bool forceAll);
    static std::string GetFeatureCapabilitiesJson();
    static std::string LoadProfilesJson();
    static std::string SaveProfilesJson(const std::string& profilesJson);
    static std::string LoadSettingsJson();
    static std::string SaveSettingsJson(const std::string& settingsJson, bool tunnelBusy);
    static std::string ParseShareLinkJson(const std::string& link);
    static std::string BuildConnectParamsJson(
        const std::string& profileId,
        bool tunEnabled,
        bool sysProxy,
        bool killSwitch
    );
    static int32_t EnableWinInetProxy(uint16_t httpPort, uint16_t socksPort);
    static int32_t DisableWinInetProxy();
    static std::string CheckUpdateJson();
    static std::string PrepareNativeUpdateJson(const std::string& snapshot);
    static std::string DownloadUpdateJson(const std::string& targetDir);
    static std::string ExtractUpdateJson(const std::string& zipPath, const std::string& stagingDir);
    static std::string VerifyCoresJson(const std::string& coresDir);
    static std::string UpdateCoresJson(const std::string& coresDir);
    static std::string FetchIpInfoJson(uint16_t httpPort);

    static std::string FuzzySearchProfilesJson(const std::string& query);
    static std::string PingAllProfilesJson();
    static std::string SmartConnectProfileJson();
    static std::string ApplyRoutingPresetJson(const std::string& presetId);
    static std::string FetchDiagnosticsJson(uint16_t httpPort);
    static std::string CheckConflictsJson(bool tunnelActive);
    static std::string MaintenanceActionJson(const std::string& action);
    static std::string PrepareTransitionUpdateJson(
        const std::string& stagingDir,
        const std::string& targetDir,
        uint32_t parentPid,
        bool cleanupWebView2
    );

    static std::string ImportShareLinkJson(const std::string& link);
    static std::string DeleteProfileJson(const std::string& profileId);
    static std::string ToggleFavoriteProfileJson(const std::string& profileId);
    static std::string LoadSubscriptionsJson();
    static std::string AddSubscriptionJson(const std::string& url, const std::string& name);
    static std::string UpdateSubscriptionJson(const std::string& subId);
    static std::string DeleteSubscriptionJson(const std::string& subId);
    static std::string ListRunningProcessesJson();
};

} // namespace BusterVPN
