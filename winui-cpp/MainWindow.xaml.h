#pragma once

#include "MainWindow.g.h"
#include "BackdropHelper.h"
#include "Localization.h"
#include "PipeClient.h"
#include "PonyCompanion.h"
#include "SystemMetrics.h"
#include "ThemeManager.h"
#include "TrayAndHotkey.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace winrt::BusterVPN::implementation {

struct ProfileEntry {
    std::string id;
    std::string name;
    std::string protocol;
    std::string countryCode;
    std::string host;
    uint16_t port{ 0 };
    std::string group;
    bool isFavorite{ false };
    int64_t latencyMs{ 0 };
};

struct SubscriptionEntry {
    std::string id;
    std::string title;
    uint32_t nodeCount{ 0 };
    std::string lastError;
    double usedBytes{};
    double totalBytes{};
    double remainingBytes{};
    int64_t expiry{};
    bool expired{};
};

struct CoreItemSnapshot {
    std::string name;
    bool present{ false };
    bool hashMatches{ false };
};

struct RoutingRuleEntry {
    std::string id;
    std::string value;
    std::string matchType{ "domainSuffix" }; // "domainSuffix" | "domainKeyword" | "ipCidr"
    std::string action{ "proxy" };           // "direct" | "proxy" | "block"
    bool enabled{ true };
    std::string createdAtUtc;
};

struct RunningProcessEntry {
    std::string name;
    std::string exeName;
    std::string path;
};

enum class ActiveTab {
    Main = 0,
    Servers = 1,
    Routing = 2,
    Settings = 3,
};

enum class UpdateState {
    Idle = 0,
    Checking = 1,
    Available = 2,
    Downloading = 3,
    Extracting = 4,
    ReadyToInstall = 5,
    Installing = 6,
    Error = 7,
};

struct MainWindow : MainWindowT<MainWindow> {
    MainWindow();
    ~MainWindow();
    bool StartInTray();

    void OnBrandLogoClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args
    );
    void OnDismissErrorClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnUpdateBannerActionClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnDismissUpdateBannerClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnOpenImportClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnCloseImportClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnImportTabLinkClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnImportTabSubClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnPasteClipboardClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSubmitImportLinkClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSubmitImportSubClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnTabMainClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnTabServersClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnTabRoutingClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnTabSettingsClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRoutingReconnectClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSplitTunnelToggleChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSplitModeBypassClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSplitModeProxyClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnOpenProcessPickerClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnBrowseExeClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnAddManualExeClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRoutingToggleChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRuleActionDirectClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRuleActionProxyClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRuleActionBlockClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnAddCustomRuleClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRefreshProcessPickerClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnCloseProcessPickerClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnProcessPickerSearchChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Controls::TextChangedEventArgs const& args
    );
    void OnMlpSecretToggled(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnMlpCompanionToggled(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnConnectClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSmartConnectClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSearchTextChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Controls::TextChangedEventArgs const& args
    );
    void OnServersSearchTextChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Controls::TextChangedEventArgs const& args
    );
    void OnSearchResultSelected(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& args
    );
    void OnSearchResultDoubleTapped(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Input::DoubleTappedRoutedEventArgs const& args
    );
    void OnRootPreviewKeyDown(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& args
    );
    void OnNetworkToggleChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnSettingsToggleChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnToggleHideIpClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRefreshExternalIpClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnPresetExceptRuClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnPresetAllTrafficClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnPresetSelectedClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnPingAllClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRefreshAllSubsClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnInstallServiceClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnStartServiceClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnAutoConnectBootToggled(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnAutostartWindowsToggled(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnLangRuClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnLangEnClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnCheckUpdateClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnDownloadUpdateClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnVerifyCoresClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnUpdateCoresClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnCheckConflictsClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnRestartServiceClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnFlushDnsClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnCleanKillSwitchClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnLogsAutoScrollToggled(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnLogsCopyAllClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnLogsClearClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnCopySelectedLogsInvoked(
        winrt::Microsoft::UI::Xaml::Input::KeyboardAccelerator const& sender,
        winrt::Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args
    );
    void OnLogsScrollBottomClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );
    void OnLogsScrollViewChanged(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::Controls::ScrollViewerViewChangedEventArgs const& args
    );
    void OnExplicitQuitClicked(
        winrt::Windows::Foundation::IInspectable const& sender,
        winrt::Microsoft::UI::Xaml::RoutedEventArgs const& args
    );

private:
    ::BusterVPN::BackdropHelper backdropHelper_;
    ::BusterVPN::PipeClient pipeClient_;
    ::BusterVPN::PonyCompanion ponyCompanion_;
    ::BusterVPN::TrayAndHotkey trayAndHotkey_;
    ::BusterVPN::LogRingBuffer logRingBuffer_;
    Microsoft::UI::Dispatching::DispatcherQueueTimer statusTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer easterEggResetTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer toastHideTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer quickAnswerHideTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer resizeDebounceTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer sessionTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer ipRefreshTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer startupUpdateTimer_{ nullptr };
    Microsoft::UI::Dispatching::DispatcherQueueTimer subscriptionTimer_{ nullptr };
    std::atomic<bool> refreshingSubs_{ false };
    std::atomic<bool> exportingZip_{ false };
    std::atomic<bool> smartPending_{ false };
    std::atomic<bool> presetPending_{ false };
    uint64_t loadSeq_{}, subSeq_{}, smartSeq_{}, capsSeq_{}, searchSeq_{}, statusSeq_{};
    bool savePending_{}, statusKnown_{}, ipStarted_{}, storageWarning_{};
    bool autoRefresh_{};
    int hours_{ 24 };
    std::vector<int> intervals_;
    std::string dnsPreset_{ "Default" };
    std::vector<std::string> customDns_;
    bool editingDns_{}, applyingDns_{}, sessionObserved_{};
    std::atomic<bool> metricsPending_{ false };
    struct Traffic {
        double rx{}, tx{}, rxSpeed{}, txSpeed{};
        uint64_t seconds{};
        bool available{};
    } traffic_;
    std::vector<ProfileEntry> profiles_;
    std::vector<ProfileEntry> filteredProfiles_;
    std::vector<ProfileEntry> serversTabFilteredProfiles_;
    bool serversSearchActive_{ false };
    std::atomic<uint64_t> serversSearchSeq_{ 0 };
    std::vector<SubscriptionEntry> subscriptions_;
    std::vector<CoreItemSnapshot> lastCoreItems_;
    std::vector<std::string> lastRawLogs_;
    std::vector<std::string> clearedLogBaseline_;
    std::vector<std::string> displayedLogs_;
    winrt::Microsoft::UI::Xaml::Controls::ScrollViewer logsInnerScroller_{ nullptr };
    bool logsInnerScrollerHooked_{ false };
    std::vector<std::pair<std::string, winrt::Microsoft::UI::Xaml::Controls::Button>> themeTiles_;
    std::string selectedProfileId_;
    std::string tunnelError_;
    std::string currentStatus_{ "disconnected" };
    std::string activeProfileName_;
    std::string activeThemeId_{ "cyber-indigo" };
    std::string activeLanguage_{ "ru" };
    std::string lastServiceState_{ "Unknown" };
    std::string lastSettingsJson_;

    // External IP bar state
    std::string externalIp_;
    std::string externalCountry_;
    std::string externalCountryCode_;
    std::string externalIsp_;
    bool externalIpError_{ false };
    bool ipAutoRetryPending_{ false };
    bool serviceKillSwitchActive_{ false };
    bool hasLeakSnapshot_{ false };
    bool dnsLeaking_{ false };
    bool webrtcLeaking_{ false };

    // Routing & Split Tunneling state
    bool splitEnabled_{ false };
    std::string splitMode_{ "bypass_selected" }; // "bypass_selected" | "proxy_selected"
    std::vector<std::string> splitBypassApps_;
    std::vector<std::string> splitProxyApps_;
    bool bypassLan_{ true };
    bool bypassRu_{ true };
    bool blockQuic_{ false };
    std::vector<RoutingRuleEntry> routingRules_;
    std::string newRuleAction_{ "proxy" }; // "direct" | "proxy" | "block"
    std::vector<RunningProcessEntry> runningProcesses_;
    bool lastThemeWasLight_{ false };
    std::atomic<bool> processesLoading_{ false };

    ActiveTab activeTab_{ ActiveTab::Main };
    HWND hwnd_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::FontFamily displayBoldFont_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::FontFamily displayFont_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::FontFamily bodyLightFont_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::FontFamily bodyFont_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::FontFamily bodyMediumFont_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::FontFamily bodySemiBoldFont_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::FontFamily monoFont_{ nullptr };
    uint16_t activeHttpPort_{ 0 };
    bool hideIp_{ false };
    bool mlpSecretUnlocked_{ false };
    bool mlpPonyCompanionEnabled_{ true };
    bool suppressToggleEvents_{ false };
    bool logsAutoScroll_{ true };
    bool programmaticLogScroll_{ false };
    bool importSubMode_{ false };
    bool explicitQuitRequested_{ false };
    bool windowHidden_{ false };
    bool windowMinimized_{ false };
    bool isResizing_{ false };
    bool hasAppliedInitialTheme_{ false };
    bool serversViewDirty_{ true };
    bool subscriptionsDirty_{ true };
    bool routingViewDirty_{ true };
    std::string activePresetId_{ "all_except_ru" };
    int easterEggClicks_{ 0 };
    std::chrono::steady_clock::time_point firstEasterEggClick_{};
    std::optional<std::chrono::steady_clock::time_point> connectedSince_;
    struct SettingsSaveGate {
        std::mutex mutex;
        std::atomic<uint64_t> latestSeq{ 0 };
        std::atomic<bool> busy{ true };
    };
    std::shared_ptr<SettingsSaveGate> settingsSaveGate_{ std::make_shared<SettingsSaveGate>() };
    std::atomic<bool> pollInFlight_{ false };
    std::atomic<bool> actionInFlight_{ false };
    std::atomic<bool> pingInFlight_{ false };
    std::atomic<bool> importInFlight_{ false };
    std::atomic<bool> ipFetchInFlight_{ false };
    std::atomic<uint64_t> ipFetchGen_{ 0 };

    // Auto-update state (persists across tab switches without re-fetching)
    UpdateState updateState_{ UpdateState::Idle };
    std::string availableUpdateVersion_;
    std::string availableUpdateNotes_;
    std::string updateSnapshot_;
    std::string preparedRunnerPath_;
    std::string preparedJobPath_;
    bool preparedHasService_{ false };
    std::atomic<bool> coreUpdateInFlight_{ false };
    std::atomic<bool> coreVerificationInFlight_{ false };
    std::string lastUpdateError_;
    bool updateBannerDismissed_{ false };
    std::atomic<bool> updateCheckInFlight_{ false };
    std::atomic<bool> updateInstallInFlight_{ false };

    [[nodiscard]] ::BusterVPN::AppLang CurrentLang() const;
    void InitializeTypographyAndAssets();
    void AttachCompositionMotion();
    void ScheduleResizeLayoutUpdate();
    void UpdateTitleBarChrome();
    void ShowTransientQuickAnswer(const std::wstring& message, int durationMs = 3000);
    void ShowPersistentQuickAnswer(const std::wstring& message);
    void SyncAllToggleSwitches(const ::BusterVPN::ThemeDefinition& theme);
    void ApplyLanguage(const std::string& langCode);
    void SetActiveTab(ActiveTab tab);
    void UpdateTabButtonStyles(bool instantPill = false);
    void UpdatePresetButtonStyles(bool instantPill = false);
    void UpdateLanguageButtons(bool instantPill = false);
    void SyncAllSlidingPills(bool instant = true);
    void RenderRoutingTab();
    void RenderSplitPresetsGrid();
    void RenderSplitActiveApps();
    void RenderCustomRulesList();
    void UpdateSplitModeButtons();
    void UpdateRuleActionButtons();
    winrt::Microsoft::UI::Xaml::Controls::ScrollViewer EnsureLogsInnerScrollViewer();
    void CopyLogLinesToClipboard(const std::vector<std::string>& lines);
    void AddSplitTunnelApp(const std::string& exeName, bool showToast = true);
    void RemoveSplitTunnelApp(const std::string& exeName);
    void LoadRunningProcessesAsync();
    void RenderProcessPickerList();
    [[nodiscard]] std::vector<std::string>& ActiveSplitAppsList();
    [[nodiscard]] const std::vector<std::string>& ActiveSplitAppsList() const;
    [[nodiscard]] bool IsActiveThemeLight() const;
    void RebuildThemesGrid();
    void UpdateThemeSelectionHighlight();
    void ApplyActiveTheme();
    void UpdateHeroVisualState();
    void StopRepeatingAnimations();
    void UpdateToggleStatusDots();
    void UpdateKillSwitchSplitHint();
    void UpdateSessionTimerDisplay();
    void SyncPonyOverlayState();
    void TriggerEasterEggFeedback(int clickCount);
    void ShowBannerToast(const std::wstring& message);
    using UiTask = std::function<void(MainWindow*)>;
    using BusyFlag = std::atomic<bool> MainWindow::*;
    void RunWorker(std::function<UiTask()> work, BusyFlag flag = nullptr, UiTask failed = {});
    void LoadProfilesAndSettings();
    void ApplyLoadedData(const std::string& profiles, const std::string& settings);
    void LoadCapabilities();
    void InitializeFeatureControls();
    void LocalizeFeatures();
    void UpdateRefreshTimer();
    void RefreshSubscriptions(bool forceAll, std::string id = {});
    void ExportDiagnostics();
    void RenderTraffic();
    void ShowStorageWarning();

    void LoadSubscriptionsAsync();
    void RefreshExternalIpAsync(bool allowRetry = false);
    void RenderExternalIpBar();
    void PollServiceStatus();
    void RefreshLogsAndMetrics();
    void UpdateLogViewerIncremental(const std::vector<std::string>& sanitizedLines);
    void RefreshServiceAndCoresAsync(bool notify = false);
    void RenderCoresStatus();
    void ApplyStatusToUi(const std::string& status, const std::string& activeProfile);
    void RenderFilteredProfiles();
    void RenderServersPage();
    void RenderSubscriptions();
    winrt::Microsoft::UI::Xaml::UIElement BuildProfileRowElement(const ProfileEntry& entry, bool compactMainView);
    winrt::Microsoft::UI::Xaml::Controls::Border CreateRoundedFlag(
        const std::string& countryCode,
        double width = 24.0,
        double height = 16.0,
        double cornerRadius = 5.0
    );
    winrt::Microsoft::UI::Xaml::Controls::Border CreateServerIconElement(
        const std::string& countryCode,
        const std::string& fallbackLabel,
        double width = 24.0,
        double height = 16.0,
        double cornerRadius = 5.0
    );
    void ConnectProfileId(const std::string& profileId);
    void ToggleFavoriteProfile(const std::string& profileId);
    void DeleteProfileById(const std::string& profileId);
    void RefreshSubscriptionById(const std::string& subId);
    void DeleteSubscriptionById(const std::string& subId);
    void RunQuickCommand(const std::string& command);
    void RunFuzzySearch(const std::string& query);
    void RunServersTabSearch(const std::string& query);
    void RunPingAll();
    void ApplyPreset(const std::string& presetId);
    void RunServiceActionWithElevation(const std::string& serviceVerb);
    void RunMaintenance(const std::string& action, bool notifyBanner = true);
    void StartUpdateCheckAsync(bool silentIfErrorOrUpToDate);
    void StartUpdateInstallPipeline();
    void ReadUpdateResult();
    void RenderUpdateUiState();
    void PersistSettingsFromUi();
    void PerformExplicitQuit(bool forUpdate = false);
    void SetWindowMinimizedState(bool minimized);
    void RestoreAndFocusWindow();
    void HideToTray();
    [[nodiscard]] bool IsTunnelBusy() const;
    void ShowError(const std::string& message);
    void ShowErrorW(const std::wstring& message);
    void ClearError();
};

} // namespace winrt::BusterVPN::implementation

namespace winrt::BusterVPN::factory_implementation {
struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};
}
