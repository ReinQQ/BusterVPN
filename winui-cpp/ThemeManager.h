#pragma once

#include <string>
#include <vector>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.h>

namespace BusterVPN {

struct ThemeDefinition {
    std::string id;
    std::wstring displayNameRu;
    winrt::Windows::UI::Color gradientFrom;
    winrt::Windows::UI::Color gradientVia;
    bool hasVia;
    winrt::Windows::UI::Color gradientTo;
    winrt::Windows::UI::Color accentPrimary;
    winrt::Windows::UI::Color accentSecondary;
    winrt::Windows::UI::Color surfaceBackdrop;
    winrt::Windows::UI::Color cardSurface;
    winrt::Windows::UI::Color cardAltSurface;
    winrt::Windows::UI::Color borderColor;
    winrt::Windows::UI::Color textPrimary;
    winrt::Windows::UI::Color textSecondary;
    winrt::Windows::UI::Color textMuted;
    bool isLight;
    bool isPony;
    std::string ponyId;
    bool canFly;
};

class ThemeManager {
public:
    static const std::vector<ThemeDefinition>& BaseThemes();
    static std::vector<ThemeDefinition> VisibleThemes(bool mlpSecretUnlocked);
    static const ThemeDefinition& FindTheme(const std::string& id);
    static std::string ResolveActiveThemeId(const std::string& requestedId, bool mlpSecretUnlocked);

    static winrt::Microsoft::UI::Xaml::Media::LinearGradientBrush CreateThemeGradient(
        const ThemeDefinition& theme
    );

    static winrt::Microsoft::UI::Xaml::Media::FontFamily ResolveLocalFont(
        const wchar_t* fileName,
        const wchar_t* familyName,
        const wchar_t* fallbackFamily
    );

    static std::wstring ResolveLocalAssetPath(const std::wstring& relativeSubpath);

    static winrt::Windows::UI::Color ComputeContrastForeground(winrt::Windows::UI::Color background);

    static void ApplyToWindow(
        winrt::Microsoft::UI::Xaml::Controls::Grid const& rootGrid,
        winrt::Microsoft::UI::Xaml::Controls::Border const& ambientGradientLayer,
        winrt::Microsoft::UI::Xaml::Controls::Border const& ambientGlowLayer,
        winrt::Microsoft::UI::Xaml::Controls::Border const& auraStrip,
        const ThemeDefinition& theme,
        bool solidBackdropFallback
    );

    static void SnapshotAmbientForCrossfade(
        winrt::Microsoft::UI::Xaml::Controls::Border const& sourceLayer,
        winrt::Microsoft::UI::Xaml::Controls::Border const& crossfadeLayer
    );

    static void UpdateHeroButtonBrushes(
        winrt::Microsoft::UI::Xaml::Controls::Grid const& rootGrid,
        const ThemeDefinition& theme,
        bool connected,
        bool transitioning,
        bool errorState
    );

    static void UpdateHeroButtonVisuals(
        winrt::Microsoft::UI::Xaml::Shapes::Path const& orbitArc,
        winrt::Microsoft::UI::Xaml::Controls::Border const& stateRim,
        const ThemeDefinition& theme,
        bool connected,
        bool transitioning,
        bool errorState
    );

    static void SyncToggleSwitchVisuals(
        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch const& toggle,
        const ThemeDefinition& theme
    );
};

} // namespace BusterVPN
