#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace BusterVPN {

enum class TrayConnectionVisual {
    Disconnected,
    Connecting,
    Connected,
    Error,
};

struct TrayCallbacks {
    std::function<void()> onOpenSearch;
    std::function<void()> onToggleConnect;
    std::function<void()> onSmartConnect;
    std::function<void()> onQuit;
};

class TrayAndHotkey final {
public:
    TrayAndHotkey() = default;
    ~TrayAndHotkey();

    TrayAndHotkey(const TrayAndHotkey&) = delete;
    TrayAndHotkey& operator=(const TrayAndHotkey&) = delete;

    bool Initialize(TrayCallbacks callbacks);
    void Shutdown();

    void SetLanguage(bool english);
    void UpdateStatus(TrayConnectionVisual visual, const std::wstring& tooltip);
    void ShowNotification(const std::wstring& title, const std::wstring& message, bool isError);

    [[nodiscard]] bool IsHotkeyRegistered() const noexcept { return hotkeyRegistered_; }
    [[nodiscard]] bool HasTrayIcon() const noexcept { return trayAdded_; }
    [[nodiscard]] bool IsInitialized() const noexcept { return hwnd_ != nullptr; }
    [[nodiscard]] bool HasLoadedAppIcon() const noexcept { return appIcon_ != nullptr; }

private:
    static constexpr UINT kTrayCallbackMsg = WM_APP + 101;
    static constexpr int kHotkeyId = 0xB057;
    static constexpr UINT kMenuOpenSearch = 1001;
    static constexpr UINT kMenuToggleConnect = 1002;
    static constexpr UINT kMenuSmartConnect = 1003;
    static constexpr UINT kMenuQuit = 1004;

    HWND hwnd_{ nullptr };
    HICON appIcon_{ nullptr };
    bool trayAdded_{ false };
    bool hotkeyRegistered_{ false };
    bool isConnected_{ false };
    bool isEnglish_{ false };
    TrayCallbacks callbacks_{};

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    HICON LoadBusterTrayIcon() const;
    void ShowContextMenu();
};

} // namespace BusterVPN
