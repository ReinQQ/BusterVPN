#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace BusterVPN {

inline constexpr wchar_t AppVersion[] = L"2.3.1";
inline constexpr wchar_t AppVersionBadge[] = L"v2.3.1";

enum class AppLang {
    Ru = 0,
    En = 1,
};

struct UiStrings {
    // Header & navigation
    const wchar_t* addHeaderBtn;
    const wchar_t* addHeaderTooltip;
    const wchar_t* quitTooltip;
    const wchar_t* tabMain;
    const wchar_t* tabServers;
    const wchar_t* tabRouting;
    const wchar_t* tabSettings;

    // Main tab
    const wchar_t* searchPlaceholder;
    const wchar_t* connectBtn;
    const wchar_t* disconnectBtn;
    const wchar_t* smartConnectTooltip;
    const wchar_t* presetExceptRu;
    const wchar_t* presetAllTraffic;
    const wchar_t* presetSelected;
    const wchar_t* tunLabel;
    const wchar_t* proxyLabel;
    const wchar_t* killSwitchLabel;
    const wchar_t* tunTooltip;
    const wchar_t* proxyTooltip;
    const wchar_t* killSwitchTooltip;
    const wchar_t* lockHint;
    const wchar_t* killSwitchSplitWarn;
    const wchar_t* emptyMainTitle;
    const wchar_t* emptyMainSubtitle;
    const wchar_t* emptySearchTitle;
    const wchar_t* emptySearchSubtitle;
    const wchar_t* addServerOrSubBtn;

    // External IP bar
    const wchar_t* externalIpTitle;
    const wchar_t* externalIpLoading;
    const wchar_t* externalIpUnknown;
    const wchar_t* externalIpProxyFailed;
    const wchar_t* externalSplitBadge;
    const wchar_t* externalIpRefreshTooltip;
    const wchar_t* hideIpTooltip;
    const wchar_t* showIpTooltip;
    const wchar_t* dnsOkBadge;
    const wchar_t* dnsLeakBadge;
    const wchar_t* webrtcOkBadge;
    const wchar_t* webrtcLeakBadge;

    // Servers tab & rows
    const wchar_t* pingAllBtn;
    const wchar_t* refreshAllSubsBtn;
    const wchar_t* autoSubs;
    const wchar_t* interval;
    const wchar_t* hours;
    const wchar_t* remaining;
    const wchar_t* expires;
    const wchar_t* expired;
    const wchar_t* updatedSubs;
    const wchar_t* failedSubs;
    const wchar_t* adBlock;
    const wchar_t* missingAds;
    const wchar_t* dnsDefault;
    const wchar_t* dnsCustom;
    const wchar_t* dnsHelp;
    const wchar_t* applyDns;
    const wchar_t* tunOnly;
    const wchar_t* speed;
    const wchar_t* session;
    const wchar_t* exportZip;
    const wchar_t* savedZip;
    const wchar_t* quarantine;
    const wchar_t* coreBusy;
    const wchar_t* waitOperation;
    const wchar_t* workerError;

    const wchar_t* activeSubsHeader;
    const wchar_t* emptyServersTitle;
    const wchar_t* emptyServersSubtitle;
    const wchar_t* favoriteTooltip;
    const wchar_t* connectRowTooltip;
    const wchar_t* deleteRowTooltip;
    const wchar_t* refreshSubTooltip;
    const wchar_t* deleteSubTooltip;
    const wchar_t* trafficLabel;

    // Import modal
    const wchar_t* importModalTitle;
    const wchar_t* importTabLink;
    const wchar_t* importTabSub;
    const wchar_t* importLinkHint;
    const wchar_t* importLinkPlaceholder;
    const wchar_t* pasteClipboardBtn;
    const wchar_t* importSubmitBtn;
    const wchar_t* importSubHint;
    const wchar_t* importSubNamePlaceholder;
    const wchar_t* importSubSubmitBtn;
    const wchar_t* clipboardEmptyMsg;
    const wchar_t* importingProfilesMsg;
    const wchar_t* loadingSubMsg;

    // Settings sections
    const wchar_t* secAppearance;
    const wchar_t* mlpSecretLabel;
    const wchar_t* mlpCompanionLabel;
    const wchar_t* secService;
    const wchar_t* svcChecking;
    const wchar_t* svcStatePrefix;
    const wchar_t* svcInstallBtn;
    const wchar_t* svcStartBtn;
    const wchar_t* svcRestartBtn;
    const wchar_t* autoConnectBootLabel;
    const wchar_t* autostartWinLabel;
    const wchar_t* minimizeTrayLabel;
    const wchar_t* languageLabel;
    const wchar_t* secUpdates;
    const wchar_t* checkUpdatesBtn;
    const wchar_t* downloadUpdateBtn;
    const wchar_t* applyUpdateBtn;
    const wchar_t* updateDefaultStatus;
    const wchar_t* checkingUpdatesStatus;
    const wchar_t* downloadingUpdateStatus;
    const wchar_t* extractingUpdateStatus;
    const wchar_t* preparingUpdateStatus;
    const wchar_t* restartingUpdateStatus;
    const wchar_t* updateBannerBtn;
    const wchar_t* updateAvailablePrefix;
    const wchar_t* coresHeader;
    const wchar_t* verifyCoresBtn;
    const wchar_t* updateCoresBtn;
    const wchar_t* updatingCoresStatus;
    const wchar_t* coreReadyLabel;
    const wchar_t* coreOutdatedLabel;
    const wchar_t* coreMissingLabel;
    const wchar_t* secDiagnostics;
    const wchar_t* checkConflictsBtn;
    const wchar_t* restartSvcDiagBtn;
    const wchar_t* flushDnsBtn;
    const wchar_t* cleanKsBtn;
    const wchar_t* diagDefaultText;
    const wchar_t* logsHeader;
    const wchar_t* logsAutoScrollLabel;
    const wchar_t* logsCopyBtn;
    const wchar_t* logsClearBtn;
    const wchar_t* logsBottomBtn;
    const wchar_t* logsEmptyToast;
    const wchar_t* logsClearedToast;

    // Toasts, quick commands & messages
    const wchar_t* mlpUnlockedToast;
    const wchar_t* profileDeletedToast;
    const wchar_t* subDeletedToast;
    const wchar_t* noSubsToast;
    const wchar_t* pingStartText;
    const wchar_t* pingDoneText;
    const wchar_t* pingDoneToast;
    const wchar_t* pingErrorText;
    const wchar_t* presetAppliedText;
    const wchar_t* presetErrorText;
    const wchar_t* statusQueryingText;
    const wchar_t* serviceUnavailableText;
    const wchar_t* ipCheckingText;
    const wchar_t* ipErrorText;
    const wchar_t* smartConnectNoProfiles;
    const wchar_t* checkConflictsError;
    const wchar_t* wininetRollbackError;
    const wchar_t* tunnelErrorTitle;
    const wchar_t* tunnelErrorBody;
    const wchar_t* tunnelDropTitle;
    const wchar_t* tunnelDropBody;
    const wchar_t* connectErrorTitle;
    const wchar_t* uacCancelledMsg;
    const wchar_t* busterctlNotFoundMsg;
    const wchar_t* ramPrefix;
    const wchar_t* ramClientLabel;

    // Routing tab & process picker
    const wchar_t* routingReconnectNote;
    const wchar_t* routingReconnectBtn;
    const wchar_t* secSplitTunnel;
    const wchar_t* splitEnableLabel;
    const wchar_t* splitModeBypassBtn;
    const wchar_t* splitModeProxyBtn;
    const wchar_t* splitPresetsHeader;
    const wchar_t* splitActiveAppsHeader;
    const wchar_t* splitEmptyAppsText;
    const wchar_t* pickRunningAppBtn;
    const wchar_t* browseExeBtn;
    const wchar_t* manualExePlaceholder;
    const wchar_t* addManualExeBtn;
    const wchar_t* secNetworkDns;
    const wchar_t* bypassLanLabel;
    const wchar_t* bypassRuLabel;
    const wchar_t* blockQuicLabel;
    const wchar_t* secCustomRules;
    const wchar_t* customRulePlaceholder;
    const wchar_t* ruleActionDirect;
    const wchar_t* ruleActionProxy;
    const wchar_t* ruleActionBlock;
    const wchar_t* addCustomRuleBtn;
    const wchar_t* customRulesEmptyText;
    const wchar_t* processPickerTitle;
    const wchar_t* processPickerSearchPlaceholder;
    const wchar_t* processPickerLoadingText;
    const wchar_t* processPickerEmptyText;
    const wchar_t* processPickerRefreshBtn;
    const wchar_t* processAddedToast;
    const wchar_t* processAlreadyAddedToast;
    const wchar_t* ruleAddedToast;
    const wchar_t* ruleInvalidToast;
    const wchar_t* reconnectingToast;

    // Hero Connect card & toggle subtitles
    const wchar_t* heroConnectTitle;
    const wchar_t* heroConnectedTitle;
    const wchar_t* heroConnectingTitle;
    const wchar_t* heroDisconnectingTitle;
    const wchar_t* heroErrorTitle;
    const wchar_t* heroNoServer;
    const wchar_t* heroClickToDisconnect;
    const wchar_t* heroClickToConnect;
    const wchar_t* tunSubtitle;
    const wchar_t* proxySubtitle;
    const wchar_t* killSwitchSubtitle;
};

class Localization final {
public:
    [[nodiscard]] static AppLang ParseLang(const std::string& code);
    [[nodiscard]] static const UiStrings& Strings(AppLang lang);
    [[nodiscard]] static const wchar_t* ThemeName(AppLang lang, const std::string& themeId);
    [[nodiscard]] static std::wstring StatusLabel(AppLang lang, const std::string& status);
    [[nodiscard]] static std::wstring ServiceStateLabel(AppLang lang, const std::string& state);
    [[nodiscard]] static std::wstring FormatConflictSummary(
        AppLang lang,
        const std::vector<std::string>& conflicts,
        const std::string& svcState,
        uint32_t activeKsRules,
        uint32_t orphanedKsRules
    );
    [[nodiscard]] static std::wstring FormatCountToast(AppLang lang, const char* kind, uint32_t count);
};

} // namespace BusterVPN
