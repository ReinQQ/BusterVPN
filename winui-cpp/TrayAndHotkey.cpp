#if defined(BUSTER_USE_PCH)
#include "pch.h"
#endif

#include "TrayAndHotkey.h"
#include "StartupLog.h"

#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace BusterVPN {

namespace {

constexpr wchar_t kTrayWindowClass[] = L"BusterVPN_TrayHotkey_HelperWnd";
constexpr UINT kTrayIconId = 1;

void CopyTruncated(wchar_t* dst, size_t dstChars, const std::wstring& src) {
    if (dstChars == 0) return;
    const size_t n = std::min(src.size(), dstChars - 1);
    std::wmemcpy(dst, src.data(), n);
    dst[n] = L'\0';
}

std::filesystem::path FindBusterIconPath() {
    wchar_t exePath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        const auto exeDir = std::filesystem::path(exePath).parent_path();
        std::error_code ec;
        for (const wchar_t* rel : { L"assets\\icons\\buster.ico", L"assets\\icons\\icon.ico" }) {
            const auto candidate = exeDir / rel;
            if (std::filesystem::is_regular_file(candidate, ec)) {
                return candidate;
            }
        }
        auto walker = exeDir;
        for (int i = 0; i < 4; ++i) {
            if (!walker.has_parent_path()) break;
            walker = walker.parent_path();
            for (const wchar_t* rel : { L"assets\\icons\\buster.ico", L"assets\\icons\\icon.ico" }) {
                const auto candidate = walker / rel;
                if (std::filesystem::is_regular_file(candidate, ec)) {
                    return candidate;
                }
            }
        }
    }
    return {};
}

} // namespace

TrayAndHotkey::~TrayAndHotkey() {
    Shutdown();
}

HICON TrayAndHotkey::LoadBusterTrayIcon() const {
    const UINT dpi = GetDpiForSystem();
    const int cx = GetSystemMetricsForDpi(SM_CXSMICON, dpi > 0 ? dpi : 96);
    const int cy = GetSystemMetricsForDpi(SM_CYSMICON, dpi > 0 ? dpi : 96);

    const auto iconPath = FindBusterIconPath();
    if (!iconPath.empty()) {
        HICON loaded = static_cast<HICON>(LoadImageW(
            nullptr,
            iconPath.c_str(),
            IMAGE_ICON,
            cx,
            cy,
            LR_LOADFROMFILE
        ));
        if (loaded != nullptr) {
            return loaded;
        }
        StartupLog::Error(
            "TrayAndHotkey::LoadBusterTrayIcon",
            static_cast<int32_t>(HRESULT_FROM_WIN32(GetLastError())),
            "LoadImageW failed for buster.ico"
        );
    } else {
        StartupLog::Error(
            "TrayAndHotkey::LoadBusterTrayIcon",
            static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)),
            "assets\\icons\\buster.ico not found next to executable"
        );
    }

    // Fallback to embedded Win32 icon resource #1 (BusterVPN.rc) rather than drawing a plain circle.
    HICON embedded = static_cast<HICON>(LoadImageW(
        GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(1),
        IMAGE_ICON,
        cx,
        cy,
        LR_DEFAULTCOLOR
    ));
    if (embedded == nullptr) {
        StartupLog::Error(
            "TrayAndHotkey::LoadBusterTrayIcon",
            static_cast<int32_t>(HRESULT_FROM_WIN32(GetLastError())),
            "Embedded resource icon #1 unavailable"
        );
    }
    return embedded;
}

bool TrayAndHotkey::Initialize(TrayCallbacks callbacks) {
    Shutdown();
    callbacks_ = std::move(callbacks);

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &TrayAndHotkey::WindowProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kTrayWindowClass;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0,
        kTrayWindowClass,
        L"BusterVPN Tray Helper",
        0,
        0,
        0,
        0,
        0,
        HWND_MESSAGE,
        nullptr,
        hInst,
        this
    );
    if (hwnd_ == nullptr) {
        return false;
    }

    appIcon_ = LoadBusterTrayIcon();

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_TIP | (appIcon_ != nullptr ? NIF_ICON : 0u);
    nid.uCallbackMessage = kTrayCallbackMsg;
    nid.hIcon = appIcon_;
    CopyTruncated(
        nid.szTip,
        ARRAYSIZE(nid.szTip),
        isEnglish_ ? L"BusterVPN — Disconnected" : L"BusterVPN — Отключён"
    );
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nid) == TRUE;

    if (trayAdded_) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }

    // Register Alt+Shift+V globally; degrade gracefully if already claimed by another app.
    hotkeyRegistered_ = RegisterHotKey(
        hwnd_,
        kHotkeyId,
        MOD_ALT | MOD_SHIFT | MOD_NOREPEAT,
        'V'
    ) == TRUE;

    return true;
}

void TrayAndHotkey::Shutdown() {
    if (hwnd_ != nullptr) {
        if (hotkeyRegistered_) {
            UnregisterHotKey(hwnd_, kHotkeyId);
            hotkeyRegistered_ = false;
        }
        if (trayAdded_) {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = hwnd_;
            nid.uID = kTrayIconId;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            trayAdded_ = false;
        }
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }

    if (appIcon_ != nullptr) {
        DestroyIcon(appIcon_);
        appIcon_ = nullptr;
    }
}

void TrayAndHotkey::SetLanguage(bool english) {
    isEnglish_ = english;
}

void TrayAndHotkey::UpdateStatus(TrayConnectionVisual visual, const std::wstring& tooltip) {
    isConnected_ = (visual == TrayConnectionVisual::Connected);
    if (!trayAdded_ || hwnd_ == nullptr) {
        return;
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_TIP | (appIcon_ != nullptr ? NIF_ICON : 0u);
    nid.hIcon = appIcon_;
    CopyTruncated(nid.szTip, ARRAYSIZE(nid.szTip), tooltip);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayAndHotkey::ShowNotification(
    const std::wstring& title,
    const std::wstring& message,
    bool isError
) {
    if (!trayAdded_ || hwnd_ == nullptr) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = isError ? NIIF_ERROR : NIIF_INFO;
    CopyTruncated(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle), title);
    CopyTruncated(nid.szInfo, ARRAYSIZE(nid.szInfo), message);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayAndHotkey::ShowContextMenu() {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    AppendMenuW(
        menu,
        MF_STRING,
        kMenuOpenSearch,
        isEnglish_ ? L"Open BusterVPN (Alt+Shift+V)" : L"Открыть BusterVPN (Alt+Shift+V)"
    );
    AppendMenuW(
        menu,
        MF_STRING,
        kMenuToggleConnect,
        isEnglish_
            ? (isConnected_ ? L"Disconnect VPN" : L"Connect VPN")
            : (isConnected_ ? L"Отключить VPN" : L"Подключить VPN")
    );
    AppendMenuW(menu, MF_STRING, kMenuSmartConnect, L"Smart Connect");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        menu,
        MF_STRING,
        kMenuQuit,
        isEnglish_ ? L"Quit (Disconnect VPN)" : L"Выход (отключить VPN)"
    );

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        pt.x,
        pt.y,
        0,
        hwnd_,
        nullptr
    );
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
    case kMenuOpenSearch:
        if (callbacks_.onOpenSearch) callbacks_.onOpenSearch();
        break;
    case kMenuToggleConnect:
        if (callbacks_.onToggleConnect) callbacks_.onToggleConnect();
        break;
    case kMenuSmartConnect:
        if (callbacks_.onSmartConnect) callbacks_.onSmartConnect();
        break;
    case kMenuQuit:
        if (callbacks_.onQuit) callbacks_.onQuit();
        break;
    default:
        break;
    }
}

LRESULT CALLBACK TrayAndHotkey::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    auto* self = reinterpret_cast<TrayAndHotkey*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_APP + 0x222: // Installer requests a graceful exit even while hidden in the tray.
        if (self->callbacks_.onQuit) self->callbacks_.onQuit();
        return 0;
    case WM_HOTKEY:
        if (static_cast<int>(wParam) == kHotkeyId && self->callbacks_.onOpenSearch) {
            self->callbacks_.onOpenSearch();
        }
        return 0;
    case kTrayCallbackMsg: {
        const UINT eventMsg = LOWORD(lParam);
        if (eventMsg == WM_LBUTTONDBLCLK || eventMsg == NIN_SELECT || eventMsg == NIN_KEYSELECT) {
            if (self->callbacks_.onOpenSearch) {
                self->callbacks_.onOpenSearch();
            }
        } else if (eventMsg == WM_RBUTTONUP || eventMsg == WM_CONTEXTMENU) {
            self->ShowContextMenu();
        }
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace BusterVPN
