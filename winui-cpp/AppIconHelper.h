#pragma once

#include <optional>
#include <string>

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace BusterVPN {

struct AppIconDescriptor {
    std::string iconStem;     // e.g. "discord", "github", "generic-exe", or "buster-png"
    std::wstring displayName; // Friendly display name (e.g. L"Discord", L"YouTube")
    bool hasDarkVariant{ false };
    bool isBusterPng{ false };
};

struct LogBadgeMatch {
    AppIconDescriptor icon;
    std::wstring badgeLabel;
};

class AppIconHelper final {
public:
    // Resolves an app icon from an executable name (e.g. "discord.exe") and optional full path
    // (checking parent folders such as "...\\Discord\\Update.exe").
    [[nodiscard]] static AppIconDescriptor ResolveProcessIcon(
        const std::string& exeName,
        const std::string& fullPath = ""
    );

    // Resolves a service icon from a domain, URL, or keyword (e.g. "youtube.com", "chatgpt.com").
    [[nodiscard]] static std::optional<AppIconDescriptor> ResolveServiceIcon(
        const std::string& text
    );

    // Parses sing-box / service log lines (`router: found process path: ...` or known service domains)
    // and returns a compact inline badge descriptor if recognized.
    [[nodiscard]] static std::optional<LogBadgeMatch> ExtractLogBadge(
        const std::string& logLine
    );

    // Creates a crisp cached SVG/PNG Image element (16 DIP default) wrapped in a subtle rounded micro-badge
    // so dark & light logos stay legible on every theme with zero runtime network requests.
    [[nodiscard]] static winrt::Microsoft::UI::Xaml::UIElement CreateIconElement(
        const AppIconDescriptor& desc,
        bool isLightTheme,
        double iconSize = 16.0,
        bool withMicroBadge = true
    );

    // Clears cached ImageSource entries (e.g. on shutdown).
    static void ClearCache();
};

} // namespace BusterVPN
