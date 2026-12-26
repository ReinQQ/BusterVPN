#include "pch.h"
#include "ThemeManager.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace BusterVPN {

namespace {

constexpr winrt::Windows::UI::Color Argb(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    return winrt::Windows::UI::Color{ a, r, g, b };
}

// Shared high-contrast frosted light palette matching Unicorn Rainbow
constexpr auto kLightBackdrop = Argb(0xEA, 0xF8, 0xFA, 0xFC);
constexpr auto kLightCard = Argb(0xF2, 0xFF, 0xFF, 0xFF);
constexpr auto kLightCardAlt = Argb(0xEE, 0xF1, 0xF5, 0xF9);
constexpr auto kLightBorder = Argb(0xFF, 0xCB, 0xD5, 0xE1);
constexpr auto kLightTextPrimary = Argb(0xFF, 0x0F, 0x17, 0x2A);
constexpr auto kLightTextSecondary = Argb(0xFF, 0x33, 0x41, 0x55);
constexpr auto kLightTextMuted = Argb(0xFF, 0x47, 0x55, 0x69);

ThemeDefinition MakeDarkPonyTheme(
    const char* id,
    const wchar_t* displayNameRu,
    winrt::Windows::UI::Color from,
    winrt::Windows::UI::Color via,
    winrt::Windows::UI::Color to,
    winrt::Windows::UI::Color accent,
    winrt::Windows::UI::Color accentSec,
    winrt::Windows::UI::Color backdropTint,
    const char* ponyId,
    bool canFly
) {
    const winrt::Windows::UI::Color card{ 0xCC, static_cast<uint8_t>(backdropTint.R + 7), static_cast<uint8_t>(backdropTint.G + 8), static_cast<uint8_t>(backdropTint.B + 12) };
    const winrt::Windows::UI::Color cardAlt{ 0xB8, static_cast<uint8_t>(backdropTint.R + 13), static_cast<uint8_t>(backdropTint.G + 14), static_cast<uint8_t>(backdropTint.B + 22) };
    const winrt::Windows::UI::Color border{ 0x66, accent.R, accent.G, accent.B };
    return ThemeDefinition{
        id,
        displayNameRu,
        from,
        via,
        true,
        to,
        accent,
        accentSec,
        Argb(0xCE, backdropTint.R, backdropTint.G, backdropTint.B),
        card,
        cardAlt,
        border,
        Argb(255, 0xF8, 0xFA, 0xFC),
        Argb(255, 0xCB, 0xD5, 0xE1),
        Argb(255, 0x94, 0xA3, 0xB8),
        false,
        true,
        ponyId,
        canFly
    };
}

ThemeDefinition MakeLightPonyTheme(
    const char* id,
    const wchar_t* displayNameRu,
    winrt::Windows::UI::Color from,
    winrt::Windows::UI::Color via,
    winrt::Windows::UI::Color to,
    winrt::Windows::UI::Color accent,
    winrt::Windows::UI::Color accentSec,
    const char* ponyId,
    bool canFly
) {
    return ThemeDefinition{
        id,
        displayNameRu,
        from,
        via,
        true,
        to,
        accent,
        accentSec,
        kLightBackdrop,
        kLightCard,
        kLightCardAlt,
        kLightBorder,
        kLightTextPrimary,
        kLightTextSecondary,
        kLightTextMuted,
        true,
        true,
        ponyId,
        canFly
    };
}

const ThemeDefinition& SunsetShimmerTheme() {
    static const ThemeDefinition t = MakeDarkPonyTheme(
        "sunset-shimmer",
        L"Сансет Шиммер",
        Argb(255, 0x99, 0x1B, 0x1B),
        Argb(255, 0xEA, 0x58, 0x0C),
        Argb(255, 0xFA, 0xCC, 0x15),
        Argb(255, 0xFB, 0xBF, 0x24),
        Argb(255, 0xEA, 0x58, 0x0C),
        Argb(255, 0x19, 0x0B, 0x0B),
        "sunset-shimmer",
        false
    );
    return t;
}

const std::vector<ThemeDefinition>& MlpExtraThemes() {
    static const std::vector<ThemeDefinition> extra = {
        MakeDarkPonyTheme(
            "twilight-sparkle",
            L"Твайлайт Спаркл",
            Argb(255, 0x2E, 0x1A, 0x47),
            Argb(255, 0x6B, 0x3F, 0xA0),
            Argb(255, 0xEC, 0x48, 0x99),
            Argb(255, 0xC0, 0x84, 0xFC),
            Argb(255, 0xEC, 0x48, 0x99),
            Argb(255, 0x13, 0x0B, 0x20),
            "twilight-sparkle",
            false
        ),
        MakeDarkPonyTheme(
            "rainbow-dash",
            L"Рэйнбоу Дэш",
            Argb(255, 0x02, 0x84, 0xC7),
            Argb(255, 0x38, 0xBD, 0xF8),
            Argb(255, 0xF4, 0x3F, 0x5E),
            Argb(255, 0x38, 0xBD, 0xF8),
            Argb(255, 0xF4, 0x3F, 0x5E),
            Argb(255, 0x08, 0x14, 0x24),
            "rainbow-dash",
            true
        ),
        MakeDarkPonyTheme(
            "applejack",
            L"Эпплджек",
            Argb(255, 0xB4, 0x53, 0x09),
            Argb(255, 0xF5, 0x9E, 0x0B),
            Argb(255, 0x84, 0xCC, 0x16),
            Argb(255, 0xFB, 0xBF, 0x24),
            Argb(255, 0x84, 0xCC, 0x16),
            Argb(255, 0x17, 0x10, 0x06),
            "applejack",
            false
        ),
        MakeLightPonyTheme(
            "rarity",
            L"Рарити",
            Argb(255, 0xF8, 0xFA, 0xFC),
            Argb(255, 0xE9, 0xD5, 0xFF),
            Argb(255, 0x7E, 0x22, 0xCE),
            Argb(255, 0x93, 0x33, 0xEA),
            Argb(255, 0x7E, 0x22, 0xCE),
            "rarity",
            false
        ),
        MakeLightPonyTheme(
            "fluttershy",
            L"Флаттершай",
            Argb(255, 0xFE, 0xF0, 0x8A),
            Argb(255, 0xFB, 0xCF, 0xE8),
            Argb(255, 0xF4, 0x72, 0xB6),
            Argb(255, 0xEC, 0x48, 0x99),
            Argb(255, 0xF4, 0x72, 0xB6),
            "fluttershy",
            true
        ),
        MakeDarkPonyTheme(
            "pinkie-pie",
            L"Пинки Пай",
            Argb(255, 0xF4, 0x72, 0xB6),
            Argb(255, 0xEC, 0x48, 0x99),
            Argb(255, 0xDB, 0x27, 0x77),
            Argb(255, 0xF9, 0xA8, 0xD4),
            Argb(255, 0xEC, 0x48, 0x99),
            Argb(255, 0x1B, 0x0B, 0x17),
            "pinkie-pie",
            false
        ),
        MakeDarkPonyTheme(
            "starlight-glimmer",
            L"Старлайт Глиммер",
            Argb(255, 0xC0, 0x84, 0xFC),
            Argb(255, 0x93, 0x33, 0xEA),
            Argb(255, 0x2D, 0xD4, 0xBF),
            Argb(255, 0x2D, 0xD4, 0xBF),
            Argb(255, 0x93, 0x33, 0xEA),
            Argb(255, 0x12, 0x0E, 0x21),
            "starlight-glimmer",
            false
        ),
        MakeLightPonyTheme(
            "celestia",
            L"Принцесса Селестия",
            Argb(255, 0xFF, 0xFF, 0xFF),
            Argb(255, 0xBA, 0xE6, 0xFD),
            Argb(255, 0xF5, 0xD0, 0xFE),
            Argb(255, 0x0E, 0xA5, 0xE9),
            Argb(255, 0xA8, 0x55, 0xF7),
            "celestia",
            true
        ),
        MakeDarkPonyTheme(
            "luna",
            L"Принцесса Луна",
            Argb(255, 0x09, 0x0D, 0x16),
            Argb(255, 0x1E, 0x1B, 0x4B),
            Argb(255, 0x43, 0x38, 0xCA),
            Argb(255, 0x81, 0x8C, 0xF8),
            Argb(255, 0x43, 0x38, 0xCA),
            Argb(255, 0x09, 0x0D, 0x18),
            "luna",
            true
        ),
        MakeLightPonyTheme(
            "cadence",
            L"Принцесса Каденс",
            Argb(255, 0xF9, 0xA8, 0xD4),
            Argb(255, 0xE8, 0x79, 0xF9),
            Argb(255, 0xFD, 0xE0, 0x47),
            Argb(255, 0xD9, 0x46, 0xEF),
            Argb(255, 0xE8, 0x79, 0xF9),
            "cadence",
            true
        ),
        MakeDarkPonyTheme(
            "trixie",
            L"Трикси",
            Argb(255, 0x1D, 0x4E, 0xD8),
            Argb(255, 0x3B, 0x82, 0xF6),
            Argb(255, 0xC4, 0xB5, 0xFD),
            Argb(255, 0x60, 0xA5, 0xFA),
            Argb(255, 0x3B, 0x82, 0xF6),
            Argb(255, 0x0B, 0x13, 0x29),
            "trixie",
            false
        ),
        MakeDarkPonyTheme(
            "dj-pon-3",
            L"Винил Скрэтч",
            Argb(255, 0x0F, 0x17, 0x2A),
            Argb(255, 0x02, 0x84, 0xC7),
            Argb(255, 0x22, 0xD3, 0xEE),
            Argb(255, 0x22, 0xD3, 0xEE),
            Argb(255, 0x02, 0x84, 0xC7),
            Argb(255, 0x0B, 0x13, 0x21),
            "dj-pon3",
            false
        ),
    };
    return extra;
}

winrt::Windows::UI::Color BlendColors(
    winrt::Windows::UI::Color base,
    winrt::Windows::UI::Color overlay,
    double t,
    uint8_t outAlpha = 255
) {
    auto lerp = [t](uint8_t a, uint8_t b) -> uint8_t {
        const double v = static_cast<double>(a) * (1.0 - t) + static_cast<double>(b) * t;
        return static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
    };
    return Argb(outAlpha, lerp(base.R, overlay.R), lerp(base.G, overlay.G), lerp(base.B, overlay.B));
}

void MutateFourStopGradient(
    winrt::Microsoft::UI::Xaml::Controls::Border const& layer,
    winrt::Windows::UI::Color c0,
    winrt::Windows::UI::Color c1,
    winrt::Windows::UI::Color c2,
    winrt::Windows::UI::Color c3
) {
    if (!layer) {
        return;
    }
    using namespace winrt::Microsoft::UI::Xaml::Media;
    if (auto existing = layer.Background().try_as<LinearGradientBrush>();
        existing && existing.GradientStops().Size() == 4) {
        existing.GradientStops().GetAt(0).Color(c0);
        existing.GradientStops().GetAt(1).Color(c1);
        existing.GradientStops().GetAt(2).Color(c2);
        existing.GradientStops().GetAt(3).Color(c3);
        return;
    }
    LinearGradientBrush grad;
    grad.StartPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
    grad.EndPoint(winrt::Windows::Foundation::Point{ 1.0f, 1.0f });
    const std::pair<double, winrt::Windows::UI::Color> stops[4] = {
        { 0.0, c0 },
        { 0.36, c1 },
        { 0.72, c2 },
        { 1.0, c3 },
    };
    for (const auto& [offset, color] : stops) {
        GradientStop gs;
        gs.Offset(offset);
        gs.Color(color);
        grad.GradientStops().Append(gs);
    }
    layer.Background(grad);
}

void MutateRadialGlow(
    winrt::Microsoft::UI::Xaml::Controls::Border const& layer,
    winrt::Windows::UI::Color centerColor,
    winrt::Windows::UI::Color midColor,
    winrt::Windows::UI::Color edgeColor
) {
    if (!layer) {
        return;
    }
    using namespace winrt::Microsoft::UI::Xaml::Media;
    if (auto existing = layer.Background().try_as<RadialGradientBrush>();
        existing && existing.GradientStops().Size() == 3) {
        existing.GradientStops().GetAt(0).Color(centerColor);
        existing.GradientStops().GetAt(1).Color(midColor);
        existing.GradientStops().GetAt(2).Color(edgeColor);
        return;
    }
    RadialGradientBrush radial;
    radial.Center(winrt::Windows::Foundation::Point{ 0.82f, 0.16f });
    radial.GradientOrigin(winrt::Windows::Foundation::Point{ 0.82f, 0.16f });
    radial.RadiusX(0.68);
    radial.RadiusY(0.56);
    const std::pair<double, winrt::Windows::UI::Color> stops[3] = {
        { 0.0, centerColor },
        { 0.52, midColor },
        { 1.0, edgeColor },
    };
    for (const auto& [offset, color] : stops) {
        GradientStop gs;
        gs.Offset(offset);
        gs.Color(color);
        radial.GradientStops().Append(gs);
    }
    layer.Background(radial);
}

winrt::Windows::UI::Color ShiftBrightness(winrt::Windows::UI::Color c, double delta) {
    auto clampByte = [](double v) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
    };
    return winrt::Windows::UI::Color{
        c.A,
        clampByte(static_cast<double>(c.R) + delta),
        clampByte(static_cast<double>(c.G) + delta),
        clampByte(static_cast<double>(c.B) + delta)
    };
}

double RelativeLuminance(winrt::Windows::UI::Color c) {
    auto linearize = [](uint8_t ch) -> double {
        const double s = static_cast<double>(ch) / 255.0;
        return (s <= 0.03928) ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linearize(c.R) + 0.7152 * linearize(c.G) + 0.0722 * linearize(c.B);
}

void UpdateResourceBrush(
    winrt::Microsoft::UI::Xaml::ResourceDictionary const& dict,
    const wchar_t* key,
    winrt::Windows::UI::Color color
) {
    if (!dict) {
        return;
    }
    auto boxKey = winrt::box_value(winrt::hstring(key));
    if (dict.HasKey(boxKey)) {
        if (auto brush = dict.Lookup(boxKey).try_as<winrt::Microsoft::UI::Xaml::Media::SolidColorBrush>()) {
            brush.Color(color);
            return;
        }
    }
    dict.Insert(boxKey, winrt::Microsoft::UI::Xaml::Media::SolidColorBrush(color));
}

void UpdateBrushColor(
    winrt::Microsoft::UI::Xaml::Controls::Grid const& rootGrid,
    const wchar_t* key,
    winrt::Windows::UI::Color color
) {
    UpdateResourceBrush(winrt::Microsoft::UI::Xaml::Application::Current().Resources(), key, color);
    if (rootGrid) {
        UpdateResourceBrush(rootGrid.Resources(), key, color);
    }
}

std::wstring GetExeDirectory() {
    wchar_t path[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return L".";
    }
    return std::filesystem::path(path).parent_path().wstring();
}

} // namespace

const std::vector<ThemeDefinition>& ThemeManager::BaseThemes() {
    static const std::vector<ThemeDefinition> themes = {
        {
            "cyber-indigo",
            L"Кибер-индиго",
            Argb(255, 0x1E, 0x1B, 0x4B),
            Argb(255, 0x4F, 0x46, 0xE5),
            false,
            Argb(255, 0x4F, 0x46, 0xE5),
            Argb(255, 0x63, 0x66, 0xF1),
            Argb(255, 0x4F, 0x46, 0xE5),
            Argb(0xCC, 0x0B, 0x11, 0x20),
            Argb(0xCC, 0x11, 0x18, 0x27),
            Argb(0xB8, 0x16, 0x20, 0x33),
            Argb(0x66, 0x63, 0x66, 0xF1),
            Argb(255, 0xF8, 0xFA, 0xFC),
            Argb(255, 0xCB, 0xD5, 0xE1),
            Argb(255, 0x94, 0xA3, 0xB8),
            false,
            false,
            "",
            false
        },
        {
            "orca",
            L"Орка",
            Argb(255, 0x44, 0xA0, 0x8D),
            Argb(255, 0x09, 0x36, 0x37),
            false,
            Argb(255, 0x09, 0x36, 0x37),
            Argb(255, 0x44, 0xA0, 0x8D),
            Argb(255, 0x09, 0x36, 0x37),
            Argb(0xCC, 0x06, 0x15, 0x17),
            Argb(0xCC, 0x0D, 0x22, 0x24),
            Argb(0xB8, 0x11, 0x2B, 0x2E),
            Argb(0x59, 0x44, 0xA0, 0x8D),
            Argb(255, 0xF0, 0xFD, 0xFA),
            Argb(255, 0xCB, 0xD5, 0xE1),
            Argb(255, 0x94, 0xB8, 0xB2),
            false,
            false,
            "",
            false
        },
        {
            "piglet",
            L"Пиглет / Неон",
            Argb(255, 0xFF, 0x2A, 0x85),
            Argb(255, 0xFF, 0xA0, 0xC5),
            false,
            Argb(255, 0xFF, 0xA0, 0xC5),
            Argb(255, 0xFF, 0x2A, 0x85),
            Argb(255, 0xFF, 0xA0, 0xC5),
            Argb(0xCC, 0x16, 0x0B, 0x14),
            Argb(0xCC, 0x22, 0x11, 0x1F),
            Argb(0xB8, 0x2B, 0x16, 0x27),
            Argb(0x59, 0xFF, 0x2A, 0x85),
            Argb(255, 0xFD, 0xF2, 0xF8),
            Argb(255, 0xE2, 0xCB, 0xD8),
            Argb(255, 0xB8, 0x94, 0xA8),
            false,
            false,
            "",
            false
        },
        {
            "purplin",
            L"Пёрплин",
            Argb(255, 0x6A, 0x30, 0x93),
            Argb(255, 0xA0, 0x44, 0xFF),
            false,
            Argb(255, 0xA0, 0x44, 0xFF),
            Argb(255, 0xA0, 0x44, 0xFF),
            Argb(255, 0x6A, 0x30, 0x93),
            Argb(0xCC, 0x11, 0x0B, 0x1C),
            Argb(0xCC, 0x1A, 0x12, 0x2B),
            Argb(0xB8, 0x23, 0x18, 0x38),
            Argb(0x59, 0xA0, 0x44, 0xFF),
            Argb(255, 0xFA, 0xF5, 0xFF),
            Argb(255, 0xD8, 0xCB, 0xE8),
            Argb(255, 0xA3, 0x94, 0xBA),
            false,
            false,
            "",
            false
        },
        {
            "sunset",
            L"Закат",
            Argb(255, 0xC0, 0x24, 0x25),
            Argb(255, 0xF0, 0xCB, 0x35),
            false,
            Argb(255, 0xF0, 0xCB, 0x35),
            Argb(255, 0xC0, 0x24, 0x25),
            Argb(255, 0xF0, 0xCB, 0x35),
            Argb(0xCC, 0x17, 0x0D, 0x0D),
            Argb(0xCC, 0x24, 0x14, 0x14),
            Argb(0xB8, 0x2E, 0x1A, 0x17),
            Argb(0x59, 0xF0, 0xCB, 0x35),
            Argb(255, 0xFF, 0xFB, 0xEB),
            Argb(255, 0xE5, 0xD5, 0xC5),
            Argb(255, 0xB8, 0x9F, 0x8E),
            false,
            false,
            "",
            false
        },
        {
            "back-to-earth",
            L"Возвращение к истокам",
            Argb(255, 0x00, 0xC9, 0xFF),
            Argb(255, 0x92, 0xFE, 0x93),
            false,
            Argb(255, 0x92, 0xFE, 0x93),
            Argb(255, 0x00, 0xC9, 0xFF),
            Argb(255, 0x92, 0xFE, 0x93),
            Argb(0xCC, 0x08, 0x14, 0x1A),
            Argb(0xCC, 0x0F, 0x1E, 0x26),
            Argb(0xB8, 0x14, 0x27, 0x30),
            Argb(0x59, 0x00, 0xC9, 0xFF),
            Argb(255, 0xF0, 0xFD, 0xFF),
            Argb(255, 0xC5, 0xDF, 0xE6),
            Argb(255, 0x8D, 0xB0, 0xBA),
            false,
            false,
            "",
            false
        },
        {
            "deep-space",
            L"Глубокий космос",
            Argb(255, 0x00, 0x00, 0x00),
            Argb(255, 0x43, 0x43, 0x43),
            false,
            Argb(255, 0x43, 0x43, 0x43),
            Argb(255, 0x64, 0x74, 0x8B),
            Argb(255, 0x33, 0x41, 0x55),
            Argb(0xDB, 0x07, 0x07, 0x09),
            Argb(0xD8, 0x12, 0x12, 0x16),
            Argb(0xCC, 0x19, 0x19, 0x1E),
            Argb(0x28, 0xFF, 0xFF, 0xFF),
            Argb(255, 0xF8, 0xFA, 0xFC),
            Argb(255, 0xCB, 0xD5, 0xE1),
            Argb(255, 0x94, 0xA3, 0xB8),
            false,
            false,
            "",
            false
        },
        {
            "unicorn-rainbow",
            L"Единорог / Светлая",
            Argb(255, 0xF7, 0xF0, 0xAC),
            Argb(255, 0xAC, 0xF7, 0xF0),
            true,
            Argb(255, 0xF0, 0xAC, 0xF7),
            Argb(255, 0x7C, 0x3A, 0xED),
            Argb(255, 0xA0, 0x44, 0xFF),
            kLightBackdrop,
            kLightCard,
            kLightCardAlt,
            kLightBorder,
            kLightTextPrimary,
            kLightTextSecondary,
            kLightTextMuted,
            true,
            false,
            "",
            false
        }
    };
    return themes;
}

std::vector<ThemeDefinition> ThemeManager::VisibleThemes(bool mlpSecretUnlocked) {
    const auto& base = BaseThemes();
    if (!mlpSecretUnlocked) {
        return base;
    }

    std::vector<ThemeDefinition> list;
    list.reserve(20);
    for (const auto& t : base) {
        if (t.id == "sunset") {
            list.push_back(SunsetShimmerTheme());
        } else {
            list.push_back(t);
        }
    }
    for (const auto& m : MlpExtraThemes()) {
        list.push_back(m);
    }
    return list;
}

const ThemeDefinition& ThemeManager::FindTheme(const std::string& id) {
    const std::string normalized = (id == "dj-pon3") ? "dj-pon-3" : id;
    for (const auto& t : BaseThemes()) {
        if (t.id == normalized) {
            return t;
        }
    }
    if (normalized == SunsetShimmerTheme().id) {
        return SunsetShimmerTheme();
    }
    for (const auto& t : MlpExtraThemes()) {
        if (t.id == normalized) {
            return t;
        }
    }
    return BaseThemes().front();
}

std::string ThemeManager::ResolveActiveThemeId(const std::string& requestedId, bool mlpSecretUnlocked) {
    std::string id = (requestedId == "dj-pon3") ? "dj-pon-3" : requestedId;
    if (!mlpSecretUnlocked) {
        if (id == "sunset-shimmer") {
            return "sunset";
        }
        for (const auto& t : BaseThemes()) {
            if (t.id == id) {
                return id;
            }
        }
        return "cyber-indigo";
    }
    if (id == "sunset") {
        return "sunset-shimmer";
    }
    const auto visible = VisibleThemes(true);
    for (const auto& t : visible) {
        if (t.id == id) {
            return id;
        }
    }
    return "cyber-indigo";
}

winrt::Microsoft::UI::Xaml::Media::LinearGradientBrush ThemeManager::CreateThemeGradient(
    const ThemeDefinition& theme
) {
    using namespace winrt::Microsoft::UI::Xaml::Media;
    LinearGradientBrush grad;
    grad.StartPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
    grad.EndPoint(winrt::Windows::Foundation::Point{ 1.0f, 1.0f });

    GradientStop s0;
    s0.Color(theme.gradientFrom);
    s0.Offset(0.0);
    grad.GradientStops().Append(s0);

    if (theme.hasVia) {
        GradientStop sVia;
        sVia.Color(theme.gradientVia);
        sVia.Offset(0.5);
        grad.GradientStops().Append(sVia);
    }

    GradientStop sEnd;
    sEnd.Color(theme.gradientTo);
    sEnd.Offset(1.0);
    grad.GradientStops().Append(sEnd);

    return grad;
}

winrt::Microsoft::UI::Xaml::Media::FontFamily ThemeManager::ResolveLocalFont(
    const wchar_t* fileName,
    const wchar_t* familyName,
    const wchar_t* fallbackFamily
) {
    const std::filesystem::path fontPath =
        std::filesystem::path(GetExeDirectory()) / L"assets" / L"fonts" / fileName;
    std::error_code ec;
    if (std::filesystem::exists(fontPath, ec)) {
        std::wstring spec = std::wstring(L"ms-appx:///assets/fonts/") + fileName + L"#" + familyName;
        if (fallbackFamily != nullptr && fallbackFamily[0] != L'\0') {
            spec += L", ";
            spec += fallbackFamily;
        }
        return winrt::Microsoft::UI::Xaml::Media::FontFamily(spec);
    }
    return winrt::Microsoft::UI::Xaml::Media::FontFamily(fallbackFamily);
}

std::wstring ThemeManager::ResolveLocalAssetPath(const std::wstring& relativeSubpath) {
    const std::filesystem::path assetPath =
        std::filesystem::path(GetExeDirectory()) / L"assets" / relativeSubpath;
    std::error_code ec;
    if (std::filesystem::exists(assetPath, ec)) {
        return assetPath.wstring();
    }
    return L"";
}

winrt::Windows::UI::Color ThemeManager::ComputeContrastForeground(winrt::Windows::UI::Color background) {
    // WCAG relative luminance threshold so bright gold/yellow/cyan/pastel accents receive deep slate text.
    return (RelativeLuminance(background) >= 0.32)
        ? Argb(255, 0x0F, 0x17, 0x2A)
        : Argb(255, 0xFF, 0xFF, 0xFF);
}

void ThemeManager::ApplyToWindow(
    winrt::Microsoft::UI::Xaml::Controls::Grid const& rootGrid,
    winrt::Microsoft::UI::Xaml::Controls::Border const& ambientGradientLayer,
    winrt::Microsoft::UI::Xaml::Controls::Border const& ambientGlowLayer,
    winrt::Microsoft::UI::Xaml::Controls::Border const& auraStrip,
    const ThemeDefinition& theme,
    bool solidBackdropFallback
) {
    using namespace winrt::Microsoft::UI::Xaml;
    using namespace winrt::Microsoft::UI::Xaml::Media;

    if (rootGrid) {
        const ElementTheme targetTheme = theme.isLight ? ElementTheme::Light : ElementTheme::Dark;
        if (rootGrid.RequestedTheme() != targetTheme) {
            rootGrid.RequestedTheme(targetTheme);
        }
    }

    const auto midColor = theme.hasVia
        ? theme.gradientVia
        : BlendColors(theme.gradientFrom, theme.gradientTo, 0.5, 255);

    // 1. Base root backdrop (keeps subtle Mica/Acrylic depth without washing out full-window gradient)
    const auto obsidianBase = Argb(255, 0x07, 0x08, 0x0C);
    const auto darkTintedBase = BlendColors(obsidianBase, theme.accentPrimary, 0.06, solidBackdropFallback ? 255 : 0xD8);
    const auto lightTintedBase = BlendColors(Argb(255, 0xFC, 0xFD, 0xFF), theme.gradientVia, 0.10, solidBackdropFallback ? 255 : 0xDC);
    const auto backdropColor = theme.isLight ? lightTintedBase : darkTintedBase;

    // 2. Full-window edge-to-edge multi-stop ambient gradient (all 15 dark + 5 light themes)
    if (theme.isLight) {
        // Luminous pastel wash per light theme (never flat blank white)
        winrt::Windows::UI::Color l0, l1, l2, l3;
        const uint8_t a = solidBackdropFallback ? 255 : 0xEC;
        if (theme.id == "cadence") {
            l0 = Argb(a, 0xFC, 0xE7, 0xF3);
            l1 = Argb(a, 0xF5, 0xD0, 0xFE);
            l2 = Argb(a, 0xFA, 0xE8, 0xFF);
            l3 = Argb(a, 0xFE, 0xF9, 0xC3);
        } else if (theme.id == "rarity") {
            l0 = Argb(a, 0xF8, 0xFA, 0xFC);
            l1 = Argb(a, 0xEF, 0xE2, 0xFF);
            l2 = Argb(a, 0xE9, 0xD5, 0xFF);
            l3 = Argb(a, 0xDD, 0xC4, 0xFE);
        } else if (theme.id == "fluttershy") {
            l0 = Argb(a, 0xFE, 0xF9, 0xC3);
            l1 = Argb(a, 0xFC, 0xE7, 0xF3);
            l2 = Argb(a, 0xFB, 0xCF, 0xE8);
            l3 = Argb(a, 0xF9, 0xB8, 0xDC);
        } else if (theme.id == "celestia") {
            l0 = Argb(a, 0xFF, 0xFF, 0xFF);
            l1 = Argb(a, 0xDF, 0xF3, 0xFE);
            l2 = Argb(a, 0xEE, 0xE6, 0xFF);
            l3 = Argb(a, 0xF7, 0xDB, 0xFE);
        } else {
            // unicorn-rainbow pastel wash
            l0 = Argb(a, 0xFE, 0xF9, 0xC3);
            l1 = Argb(a, 0xD1, 0xFA, 0xE5);
            l2 = Argb(a, 0xE0, 0xF2, 0xFE);
            l3 = Argb(a, 0xF5, 0xD0, 0xFE);
        }
        MutateFourStopGradient(ambientGradientLayer, l0, l1, l2, l3);
        MutateRadialGlow(
            ambientGlowLayer,
            Argb(0x28, theme.accentPrimary.R, theme.accentPrimary.G, theme.accentPrimary.B),
            Argb(0x10, theme.accentSecondary.R, theme.accentSecondary.G, theme.accentSecondary.B),
            Argb(0x00, theme.accentSecondary.R, theme.accentSecondary.G, theme.accentSecondary.B)
        );
    } else if (theme.id == "deep-space") {
        // Moody slate-cyan nebula wash for Deep Space (never flat dead black)
        MutateFourStopGradient(
            ambientGradientLayer,
            Argb(0x6C, 0x1E, 0x29, 0x3B),
            Argb(0x46, 0x16, 0x23, 0x38),
            Argb(0x2C, 0x0F, 0x1A, 0x2C),
            Argb(0x14, 0x0B, 0x12, 0x20)
        );
        MutateRadialGlow(
            ambientGlowLayer,
            Argb(0x32, 0x38, 0xBD, 0xF8),
            Argb(0x14, 0x64, 0x74, 0x8B),
            Argb(0x00, 0x0B, 0x12, 0x20)
        );
    } else {
        // Rich atmospheric diagonal wash (top-left ~34% -> mid ~22% -> lower-right ~14% -> tinted obsidian)
        MutateFourStopGradient(
            ambientGradientLayer,
            Argb(0x58, theme.gradientFrom.R, theme.gradientFrom.G, theme.gradientFrom.B),
            Argb(0x3A, midColor.R, midColor.G, midColor.B),
            Argb(0x26, theme.gradientTo.R, theme.gradientTo.G, theme.gradientTo.B),
            Argb(0x14, theme.accentSecondary.R, theme.accentSecondary.G, theme.accentSecondary.B)
        );
        MutateRadialGlow(
            ambientGlowLayer,
            Argb(0x34, theme.accentPrimary.R, theme.accentPrimary.G, theme.accentPrimary.B),
            Argb(0x14, midColor.R, midColor.G, midColor.B),
            Argb(0x00, theme.gradientTo.R, theme.gradientTo.G, theme.gradientTo.B)
        );
    }

    const auto accentText = ComputeContrastForeground(theme.accentPrimary);
    const auto accentHover = ShiftBrightness(theme.accentPrimary, theme.isLight ? -16.0 : 22.0);
    const auto accentPressed = ShiftBrightness(theme.accentPrimary, theme.isLight ? -30.0 : -18.0);

    // Liquid Glass card surfaces so the full-window gradient shines softly through every panel
    const auto glassCard = theme.isLight
        ? Argb(0xCC, 0xFF, 0xFF, 0xFF)
        : BlendColors(Argb(255, 0x0D, 0x11, 0x1C), theme.cardSurface, 0.45, 0x7A);
    const auto glassCardAlt = theme.isLight
        ? Argb(0xB4, 0xFF, 0xFF, 0xFF)
        : BlendColors(Argb(255, 0x12, 0x18, 0x28), theme.cardAltSurface, 0.45, 0x6A);
    const auto toastSolid = theme.isLight
        ? Argb(0xF6, 0xFF, 0xFF, 0xFF)
        : BlendColors(Argb(255, 0x0C, 0x10, 0x1B), theme.cardSurface, 0.50, 0xF4);

    const auto subtleBorder = theme.isLight ? Argb(0x2A, 0x0F, 0x17, 0x2A) : Argb(0x22, 0xFF, 0xFF, 0xFF);
    const auto structuralBorder = theme.isLight ? Argb(0x36, 0x0F, 0x17, 0x2A) : Argb(0x2E, 0xFF, 0xFF, 0xFF);
    const auto rowHover = theme.isLight ? Argb(0x14, 0x0F, 0x17, 0x2A) : Argb(0x18, 0xFF, 0xFF, 0xFF);

    const auto secBg = theme.isLight
        ? Argb(0xC8, 0xFF, 0xFF, 0xFF)
        : BlendColors(Argb(255, 0x16, 0x1F, 0x30), theme.accentPrimary, 0.08, 0x7E);
    const auto secHover = theme.isLight
        ? Argb(0xEC, 0xF1, 0xF5, 0xF9)
        : BlendColors(Argb(255, 0x24, 0x32, 0x4A), theme.accentPrimary, 0.14, 0xB8);
    const auto secPressed = theme.isLight
        ? Argb(0xFF, 0xE2, 0xE8, 0xF0)
        : BlendColors(Argb(255, 0x2E, 0x3D, 0x56), theme.accentPrimary, 0.18, 0xD8);
    const auto swatchBorder = theme.isLight ? Argb(0x2E, 0x0F, 0x17, 0x2A) : Argb(0x30, 0xFF, 0xFF, 0xFF);

    UpdateBrushColor(rootGrid, L"BusterSurfaceBrush", backdropColor);
    UpdateBrushColor(rootGrid, L"BusterCardBrush", glassCard);
    UpdateBrushColor(rootGrid, L"BusterCardAltBrush", glassCardAlt);
    UpdateBrushColor(rootGrid, L"BusterBorderBrush", structuralBorder);
    UpdateBrushColor(rootGrid, L"BusterSubtleBorderBrush", subtleBorder);
    UpdateBrushColor(rootGrid, L"BusterRowHoverBrush", rowHover);
    UpdateBrushColor(rootGrid, L"BusterAccentBrush", theme.accentPrimary);
    UpdateBrushColor(rootGrid, L"BusterAccentHoverBrush", accentHover);
    UpdateBrushColor(rootGrid, L"BusterAccentPressedBrush", accentPressed);
    UpdateBrushColor(rootGrid, L"BusterAccentSecondaryBrush", theme.accentSecondary);
    UpdateBrushColor(rootGrid, L"BusterAccentTextBrush", accentText);
    UpdateBrushColor(rootGrid, L"BusterSecondaryBgBrush", secBg);
    UpdateBrushColor(rootGrid, L"BusterSecondaryHoverBrush", secHover);
    UpdateBrushColor(rootGrid, L"BusterSecondaryPressedBrush", secPressed);
    UpdateBrushColor(rootGrid, L"BusterSwatchBorderBrush", swatchBorder);
    UpdateBrushColor(rootGrid, L"BusterSwatchSelectedBrush", theme.accentPrimary);
    UpdateBrushColor(rootGrid, L"BusterTextPrimaryBrush", theme.textPrimary);
    UpdateBrushColor(rootGrid, L"BusterTextSecondaryBrush", theme.textSecondary);
    UpdateBrushColor(rootGrid, L"BusterTextMutedBrush", theme.textMuted);
    UpdateBrushColor(rootGrid, L"BusterToastBrush", toastSolid);

    const auto offTrack = theme.isLight ? Argb(0xD8, 0xE2, 0xE8, 0xF0) : Argb(0xA6, 0x1E, 0x29, 0x3B);
    const auto offTrackHover = theme.isLight ? Argb(0xFF, 0xCB, 0xD5, 0xE1) : Argb(0xD8, 0x33, 0x41, 0x55);
    const auto offBorder = theme.isLight ? Argb(255, 0x64, 0x74, 0x8B) : Argb(255, 0x64, 0x74, 0x8B);
    const auto offBorderHover = theme.isLight ? Argb(255, 0x47, 0x55, 0x69) : Argb(255, 0x94, 0xA3, 0xB8);
    const auto offKnob = theme.isLight ? Argb(255, 0x33, 0x41, 0x55) : Argb(255, 0xE2, 0xE8, 0xF0);

    // Mutate our self-contained BusterToggleSwitchStyle brushes in place (instant GPU update, zero flicker).
    UpdateBrushColor(rootGrid, L"BusterToggleOffTrackBrush", offTrack);
    UpdateBrushColor(rootGrid, L"BusterToggleOffTrackHoverBrush", offTrackHover);
    UpdateBrushColor(rootGrid, L"BusterToggleOffBorderBrush", offBorder);
    UpdateBrushColor(rootGrid, L"BusterToggleOffBorderHoverBrush", offBorderHover);
    UpdateBrushColor(rootGrid, L"BusterToggleOffKnobBrush", offKnob);
    UpdateBrushColor(rootGrid, L"BusterToggleOnTrackBrush", theme.accentPrimary);
    UpdateBrushColor(rootGrid, L"BusterToggleOnTrackHoverBrush", accentHover);
    UpdateBrushColor(rootGrid, L"BusterToggleOnKnobBrush", accentText);

    UpdateBrushColor(rootGrid, L"BusterHintBrush", theme.isLight ? Argb(255, 0x80, 0x45, 0x06) : Argb(255, 0xF6, 0xC5, 0x71));
    UpdateBrushColor(rootGrid, L"BusterExpiredBrush", theme.isLight ? Argb(255, 0xA1, 0x17, 0x40) : Argb(255, 0xFF, 0x98, 0xAC));
    if (theme.isLight) {
        UpdateBrushColor(rootGrid, L"BusterEmeraldBrush", Argb(255, 0x05, 0x96, 0x69));
        UpdateBrushColor(rootGrid, L"BusterAmberBrush", Argb(255, 0xD9, 0x77, 0x06));
        UpdateBrushColor(rootGrid, L"BusterRoseBrush", Argb(255, 0xE1, 0x1D, 0x48));
    } else {
        UpdateBrushColor(rootGrid, L"BusterEmeraldBrush", Argb(255, 0x10, 0xB9, 0x81));
        UpdateBrushColor(rootGrid, L"BusterAmberBrush", Argb(255, 0xF5, 0x9E, 0x0B));
        UpdateBrushColor(rootGrid, L"BusterRoseBrush", Argb(255, 0xF4, 0x3F, 0x5E));
    }

    if (auraStrip) {
        if (auto existingGrad = auraStrip.Background().try_as<LinearGradientBrush>();
            existingGrad && existingGrad.GradientStops().Size() == 3) {
            existingGrad.GradientStops().GetAt(0).Color(theme.gradientFrom);
            existingGrad.GradientStops().GetAt(1).Color(midColor);
            existingGrad.GradientStops().GetAt(2).Color(theme.gradientTo);
        } else {
            LinearGradientBrush grad;
            grad.StartPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
            grad.EndPoint(winrt::Windows::Foundation::Point{ 1.0f, 1.0f });
            GradientStop s0; s0.Color(theme.gradientFrom); s0.Offset(0.0);
            GradientStop s1; s1.Color(midColor); s1.Offset(0.5);
            GradientStop s2; s2.Color(theme.gradientTo); s2.Offset(1.0);
            grad.GradientStops().Append(s0);
            grad.GradientStops().Append(s1);
            grad.GradientStops().Append(s2);
            auraStrip.Background(grad);
        }
    }

    if (rootGrid) {
        if (auto existingBg = rootGrid.Background().try_as<SolidColorBrush>()) {
            existingBg.Color(backdropColor);
        } else {
            rootGrid.Background(SolidColorBrush(backdropColor));
        }
    }
}

void ThemeManager::SnapshotAmbientForCrossfade(
    winrt::Microsoft::UI::Xaml::Controls::Border const& sourceLayer,
    winrt::Microsoft::UI::Xaml::Controls::Border const& crossfadeLayer
) {
    if (!sourceLayer || !crossfadeLayer) {
        return;
    }
    using namespace winrt::Microsoft::UI::Xaml::Media;
    auto srcGrad = sourceLayer.Background().try_as<LinearGradientBrush>();
    if (!srcGrad || srcGrad.GradientStops().Size() < 4) {
        return;
    }
    MutateFourStopGradient(
        crossfadeLayer,
        srcGrad.GradientStops().GetAt(0).Color(),
        srcGrad.GradientStops().GetAt(1).Color(),
        srcGrad.GradientStops().GetAt(2).Color(),
        srcGrad.GradientStops().GetAt(3).Color()
    );
}

void ThemeManager::UpdateHeroButtonBrushes(
    winrt::Microsoft::UI::Xaml::Controls::Grid const& rootGrid,
    const ThemeDefinition& theme,
    bool connected,
    bool transitioning,
    bool errorState
) {
    const auto accent = theme.accentPrimary;
    const auto rose = theme.isLight ? Argb(255, 0xE1, 0x1D, 0x48) : Argb(255, 0xF4, 0x3F, 0x5E);

    // Flat idle surface: pure crisp white on Light themes (never dark!), subtle lifted fill on Dark themes.
    const auto idleBg = theme.isLight
        ? Argb(255, 0xFF, 0xFF, 0xFF)
        : Argb(0x14, 0xFF, 0xFF, 0xFF);
    const auto hoverBg = connected
        ? (theme.isLight ? Argb(0x16, 0x00, 0x00, 0x00) : Argb(0x1C, 0xFF, 0xFF, 0xFF))
        : (theme.isLight ? Argb(255, 0xF4, 0xF7, 0xFB) : Argb(0x1E, 0xFF, 0xFF, 0xFF));

    UpdateBrushColor(rootGrid, L"BusterHeroButtonBgBrush", idleBg);
    UpdateBrushColor(rootGrid, L"BusterHeroButtonHoverBrush", hoverBg);
    UpdateBrushColor(rootGrid, L"BusterHeroConnectedBgBrush", accent);
    UpdateBrushColor(rootGrid, L"BusterHeroButtonHoverBorderBrush", errorState ? rose : accent);

    if (connected) {
        const auto fg = ComputeContrastForeground(accent);
        const auto connectedHairline = theme.isLight
            ? Argb(0x24, 0x0F, 0x17, 0x2A)
            : Argb(0x33, 0xFF, 0xFF, 0xFF);
        UpdateBrushColor(rootGrid, L"BusterHeroButtonBorderBrush", connectedHairline);
        UpdateBrushColor(rootGrid, L"BusterHeroButtonIconBrush", fg);
        return;
    }

    if (transitioning) {
        const auto idleBorder = theme.isLight
            ? Argb(255, 0xCB, 0xD5, 0xE1)
            : Argb(0x2E, 0xFF, 0xFF, 0xFF);
        UpdateBrushColor(rootGrid, L"BusterHeroButtonBorderBrush", idleBorder);
        UpdateBrushColor(rootGrid, L"BusterHeroButtonIconBrush", accent);
        return;
    }

    if (errorState) {
        UpdateBrushColor(rootGrid, L"BusterHeroButtonBorderBrush", rose);
        UpdateBrushColor(rootGrid, L"BusterHeroButtonIconBrush", rose);
        return;
    }

    if (theme.isLight) {
        UpdateBrushColor(rootGrid, L"BusterHeroButtonBorderBrush", Argb(255, 0xCB, 0xD5, 0xE1));
        UpdateBrushColor(rootGrid, L"BusterHeroButtonIconBrush", Argb(255, 0x0F, 0x17, 0x2A));
    } else {
        UpdateBrushColor(rootGrid, L"BusterHeroButtonBorderBrush", Argb(0x2E, 0xFF, 0xFF, 0xFF));
        UpdateBrushColor(rootGrid, L"BusterHeroButtonIconBrush", Argb(255, 0xF8, 0xFA, 0xFC));
    }
}

void ThemeManager::UpdateHeroButtonVisuals(
    winrt::Microsoft::UI::Xaml::Shapes::Path const& orbitArc,
    winrt::Microsoft::UI::Xaml::Controls::Border const& stateRim,
    const ThemeDefinition& theme,
    bool connected,
    bool /*transitioning*/,
    bool /*errorState*/
) {
    using namespace winrt::Microsoft::UI::Xaml;
    using namespace winrt::Microsoft::UI::Xaml::Media;

    // Single crisp 2px solid accent progress arc along the exact button perimeter.
    if (orbitArc) {
        if (auto existing = orbitArc.Stroke().try_as<SolidColorBrush>()) {
            existing.Color(theme.accentPrimary);
        } else {
            orbitArc.Stroke(SolidColorBrush(theme.accentPrimary));
        }
    }

    // Crisp 1.5px border in idle/connecting/error; subtle 1px hairline when connected.
    if (stateRim) {
        const double targetThickness = connected ? 1.0 : 1.5;
        if (std::abs(stateRim.BorderThickness().Left - targetThickness) > 0.05) {
            stateRim.BorderThickness(ThicknessHelper::FromUniformLength(targetThickness));
        }
    }
}

void ThemeManager::SyncToggleSwitchVisuals(
    winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch const& toggle,
    const ThemeDefinition& theme
) {
    if (!toggle) {
        return;
    }
    // BusterToggleSwitchStyle binds exclusively to live-mutated BusterToggle* SolidColorBrushes,
    // so only sync ElementTheme if Dark <-> Light polarity changed (zero ResourceDictionary churn).
    const auto target = theme.isLight
        ? winrt::Microsoft::UI::Xaml::ElementTheme::Light
        : winrt::Microsoft::UI::Xaml::ElementTheme::Dark;
    if (toggle.RequestedTheme() != target) {
        toggle.RequestedTheme(target);
    }
}

} // namespace BusterVPN
