#pragma once

#include <windows.h>
#include <functional>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.h>

namespace BusterVPN {

class WindowPositioner {
public:
    static constexpr int kDefaultWindowWidthDip = 940;
    static constexpr int kDefaultWindowHeightDip = 620;
    static constexpr int kMinWindowWidthDip = 840;
    static constexpr int kMinWindowHeightDip = 560;
    static constexpr double kMinCaptionRightInsetDip = 144.0;

    static HWND GetWindowHandle(winrt::Microsoft::UI::Xaml::Window const& window);

    static void ConfigureCompactChrome(
        winrt::Microsoft::UI::Xaml::Window const& window,
        winrt::Microsoft::UI::Windowing::AppWindow const& appWindow
    );

    static void InstallMinSizeSubclass(
        HWND hwnd,
        int minWidthDip = kMinWindowWidthDip,
        int minHeightDip = kMinWindowHeightDip,
        std::function<void()> onDpiChanged = nullptr,
        std::function<void(bool)> onResizeStateChanged = nullptr,
        std::function<void(bool)> onMinimizeStateChanged = nullptr
    );

    static void RemoveMinSizeSubclass(HWND hwnd);

    static void ApplyTitleBarTheme(
        winrt::Microsoft::UI::Windowing::AppWindow const& appWindow,
        bool isLightTheme,
        winrt::Windows::UI::Color textPrimary
    );

    static void UpdateTitleBarLayout(
        HWND hwnd,
        winrt::Microsoft::UI::Windowing::AppWindow const& appWindow,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& headerElement,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& brandElement,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& actionsElement,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& rightInsetSpacer
    );

    static void PositionPopoverSafely(
        HWND hwnd,
        winrt::Microsoft::UI::Windowing::AppWindow const& appWindow,
        int dipWidth = kDefaultWindowWidthDip,
        int dipHeight = kDefaultWindowHeightDip
    );
};

} // namespace BusterVPN
