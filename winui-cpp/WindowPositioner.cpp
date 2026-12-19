#include "pch.h"
#include "WindowPositioner.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <vector>

namespace BusterVPN {

namespace {

constexpr UINT_PTR kMinSizeSubclassId = 0xB0570001u;

struct SubclassState {
    int minWidthDip{ WindowPositioner::kMinWindowWidthDip };
    int minHeightDip{ WindowPositioner::kMinWindowHeightDip };
    std::function<void()> onDpiChanged;
    std::function<void(bool)> onResizeStateChanged;
    std::function<void(bool)> onMinimizeStateChanged;
};

std::unordered_map<HWND, std::vector<winrt::Windows::Graphics::RectInt32>>& LastDragRectCache() {
    static std::unordered_map<HWND, std::vector<winrt::Windows::Graphics::RectInt32>> cache;
    return cache;
}

bool RectVectorsEqual(
    const std::vector<winrt::Windows::Graphics::RectInt32>& a,
    const std::vector<winrt::Windows::Graphics::RectInt32>& b
) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].X != b[i].X || a[i].Y != b[i].Y ||
            a[i].Width != b[i].Width || a[i].Height != b[i].Height) {
            return false;
        }
    }
    return true;
}

int ScaleDipToPx(int dip, UINT dpi) {
    return MulDiv(dip, static_cast<int>(dpi), 96);
}

UINT QueryMonitorDpi(HMONITOR monitor, HWND hwnd) {
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (monitor != nullptr && SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        return std::max<UINT>(96, dpiX);
    }
    if (hwnd != nullptr) {
        const UINT wDpi = GetDpiForWindow(hwnd);
        if (wDpi >= 96) {
            return wDpi;
        }
    }
    return 96;
}

LRESULT CALLBACK MinMaxSubclassProc(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR subclassId,
    DWORD_PTR refData
) {
    auto* state = reinterpret_cast<SubclassState*>(refData);
    if (msg == WM_GETMINMAXINFO && state != nullptr) {
        const LRESULT defRes = DefSubclassProc(hwnd, msg, wParam, lParam);
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        if (mmi != nullptr) {
            const UINT dpi = QueryMonitorDpi(nullptr, hwnd);
            mmi->ptMinTrackSize.x = std::max<LONG>(mmi->ptMinTrackSize.x, ScaleDipToPx(state->minWidthDip, dpi));
            mmi->ptMinTrackSize.y = std::max<LONG>(mmi->ptMinTrackSize.y, ScaleDipToPx(state->minHeightDip, dpi));
        }
        return defRes;
    }

    if (msg == WM_ENTERSIZEMOVE && state != nullptr) {
        if (state->onResizeStateChanged) {
            state->onResizeStateChanged(true);
        }
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }

    if (msg == WM_EXITSIZEMOVE && state != nullptr) {
        const LRESULT defRes = DefSubclassProc(hwnd, msg, wParam, lParam);
        if (state->onResizeStateChanged) {
            state->onResizeStateChanged(false);
        }
        return defRes;
    }

    if (msg == WM_SIZE && state != nullptr) {
        const LRESULT defRes = DefSubclassProc(hwnd, msg, wParam, lParam);
        if (state->onMinimizeStateChanged) {
            if (wParam == SIZE_MINIMIZED) {
                state->onMinimizeStateChanged(true);
            } else if (wParam == SIZE_RESTORED || wParam == SIZE_MAXIMIZED) {
                state->onMinimizeStateChanged(false);
            }
        }
        return defRes;
    }

    if (msg == WM_DPICHANGED && state != nullptr) {
        const LRESULT defRes = DefSubclassProc(hwnd, msg, wParam, lParam);
        if (state->onDpiChanged) {
            state->onDpiChanged();
        }
        return defRes;
    }

    if (msg == WM_NCDESTROY) {
        LastDragRectCache().erase(hwnd);
        RemoveWindowSubclass(hwnd, &MinMaxSubclassProc, subclassId);
        delete state;
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

} // namespace

HWND WindowPositioner::GetWindowHandle(winrt::Microsoft::UI::Xaml::Window const& window) {
    if (!window) {
        return nullptr;
    }
    HWND hwnd = nullptr;
    if (auto native = window.try_as<::IWindowNative>()) {
        native->get_WindowHandle(&hwnd);
    }
    return hwnd;
}

void WindowPositioner::ConfigureCompactChrome(
    winrt::Microsoft::UI::Xaml::Window const& window,
    winrt::Microsoft::UI::Windowing::AppWindow const& appWindow
) {
    if (window) {
        window.ExtendsContentIntoTitleBar(true);
    }
    if (!appWindow) {
        return;
    }
    if (auto presenter = appWindow.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()) {
        presenter.IsMaximizable(true);
        presenter.IsMinimizable(true);
        presenter.IsResizable(true);
        presenter.SetBorderAndTitleBar(true, true);
    }
    if (winrt::Microsoft::UI::Windowing::AppWindowTitleBar::IsCustomizationSupported()) {
        auto titleBar = appWindow.TitleBar();
        titleBar.ExtendsContentIntoTitleBar(true);
        titleBar.PreferredHeightOption(winrt::Microsoft::UI::Windowing::TitleBarHeightOption::Tall);
    }
}

void WindowPositioner::InstallMinSizeSubclass(
    HWND hwnd,
    int minWidthDip,
    int minHeightDip,
    std::function<void()> onDpiChanged,
    std::function<void(bool)> onResizeStateChanged,
    std::function<void(bool)> onMinimizeStateChanged
) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return;
    }
    RemoveMinSizeSubclass(hwnd);
    auto state = std::make_unique<SubclassState>();
    state->minWidthDip = std::max(400, minWidthDip);
    state->minHeightDip = std::max(480, minHeightDip);
    state->onDpiChanged = std::move(onDpiChanged);
    state->onResizeStateChanged = std::move(onResizeStateChanged);
    state->onMinimizeStateChanged = std::move(onMinimizeStateChanged);
    if (SetWindowSubclass(hwnd, &MinMaxSubclassProc, kMinSizeSubclassId, reinterpret_cast<DWORD_PTR>(state.get()))) {
        state.release();
    }
}

void WindowPositioner::RemoveMinSizeSubclass(HWND hwnd) {
    LastDragRectCache().erase(hwnd);
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return;
    }
    DWORD_PTR refData = 0;
    if (GetWindowSubclass(hwnd, &MinMaxSubclassProc, kMinSizeSubclassId, &refData)) {
        RemoveWindowSubclass(hwnd, &MinMaxSubclassProc, kMinSizeSubclassId);
        delete reinterpret_cast<SubclassState*>(refData);
    }
}

void WindowPositioner::ApplyTitleBarTheme(
    winrt::Microsoft::UI::Windowing::AppWindow const& appWindow,
    bool isLightTheme,
    winrt::Windows::UI::Color textPrimary
) {
    if (!appWindow || !winrt::Microsoft::UI::Windowing::AppWindowTitleBar::IsCustomizationSupported()) {
        return;
    }
    auto tb = appWindow.TitleBar();
    const winrt::Windows::UI::Color transparent{ 0, 0, 0, 0 };
    const winrt::Windows::UI::Color hoverBg = isLightTheme
        ? winrt::Windows::UI::Color{ 0x1A, 0x0F, 0x17, 0x2A }
        : winrt::Windows::UI::Color{ 0x24, 0xFF, 0xFF, 0xFF };
    const winrt::Windows::UI::Color pressedBg = isLightTheme
        ? winrt::Windows::UI::Color{ 0x2A, 0x0F, 0x17, 0x2A }
        : winrt::Windows::UI::Color{ 0x36, 0xFF, 0xFF, 0xFF };
    const winrt::Windows::UI::Color inactiveFg{
        0x99, textPrimary.R, textPrimary.G, textPrimary.B
    };

    tb.ButtonBackgroundColor(transparent);
    tb.ButtonInactiveBackgroundColor(transparent);
    tb.ButtonForegroundColor(textPrimary);
    tb.ButtonHoverForegroundColor(textPrimary);
    tb.ButtonHoverBackgroundColor(hoverBg);
    tb.ButtonPressedForegroundColor(textPrimary);
    tb.ButtonPressedBackgroundColor(pressedBg);
    tb.ButtonInactiveForegroundColor(inactiveFg);
}

void WindowPositioner::UpdateTitleBarLayout(
    HWND hwnd,
    winrt::Microsoft::UI::Windowing::AppWindow const& appWindow,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& headerElement,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& brandElement,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& actionsElement,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& rightInsetSpacer
) {
    if (!appWindow || !winrt::Microsoft::UI::Windowing::AppWindowTitleBar::IsCustomizationSupported()) {
        return;
    }

    double scale = 1.0;
    if (headerElement && headerElement.XamlRoot()) {
        const double rs = headerElement.XamlRoot().RasterizationScale();
        if (rs > 0.1) {
            scale = rs;
        }
    } else if (hwnd != nullptr) {
        scale = static_cast<double>(QueryMonitorDpi(nullptr, hwnd)) / 96.0;
    }

    auto tb = appWindow.TitleBar();
    const int rightInsetPx = tb.RightInset();
    // Always reserve >= 144 DIP so all 3 active caption buttons (—, □, ×) never touch custom header buttons.
    const double insetDip = std::max(
        kMinCaptionRightInsetDip,
        (static_cast<double>(rightInsetPx) / scale) + 8.0
    );
    if (rightInsetSpacer) {
        const double currentWidth = rightInsetSpacer.Width();
        if (std::isnan(currentWidth) || std::abs(currentWidth - insetDip) > 0.5) {
            rightInsetSpacer.Width(insetDip);
        }
    }

    if (!headerElement) {
        return;
    }
    const double headerW = headerElement.ActualWidth();
    const double headerH = headerElement.ActualHeight();
    if (headerW <= 1.0 || headerH <= 1.0) {
        return;
    }

    try {
        auto headerTransform = headerElement.TransformToVisual(nullptr);
        const auto headerTopLeft = headerTransform.TransformPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
        const double headerBottomDip = static_cast<double>(headerTopLeft.Y) + headerH;
        const double safeRightDip = static_cast<double>(headerTopLeft.X) + headerW - insetDip;

        double brandLeftDip = static_cast<double>(headerTopLeft.X);
        double brandRightDip = brandLeftDip;
        double brandTopDip = static_cast<double>(headerTopLeft.Y);
        if (brandElement && brandElement.ActualWidth() > 1.0) {
            auto brandTransform = brandElement.TransformToVisual(nullptr);
            const auto brandTopLeft = brandTransform.TransformPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
            brandLeftDip = static_cast<double>(brandTopLeft.X);
            brandTopDip = static_cast<double>(brandTopLeft.Y);
            brandRightDip = brandLeftDip + brandElement.ActualWidth();
        }

        double actionsLeftDip = safeRightDip;
        double actionsRightDip = safeRightDip;
        if (actionsElement && actionsElement.ActualWidth() > 1.0) {
            auto actionsTransform = actionsElement.TransformToVisual(nullptr);
            const auto actionsTopLeft = actionsTransform.TransformPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
            actionsLeftDip = static_cast<double>(actionsTopLeft.X);
            actionsRightDip = actionsLeftDip + actionsElement.ActualWidth();
        }

        std::vector<winrt::Windows::Graphics::RectInt32> rects;
        auto pushDipRect = [&](double x1, double y1, double x2, double y2) {
            const double w = x2 - x1;
            const double h = y2 - y1;
            if (w >= 4.0 && h >= 4.0) {
                rects.push_back(winrt::Windows::Graphics::RectInt32{
                    std::max<int32_t>(0, static_cast<int32_t>(std::floor(x1 * scale))),
                    std::max<int32_t>(0, static_cast<int32_t>(std::floor(y1 * scale))),
                    std::max<int32_t>(1, static_cast<int32_t>(std::ceil(w * scale))),
                    std::max<int32_t>(1, static_cast<int32_t>(std::ceil(h * scale)))
                });
            }
        };

        // 1. Top bezel strip across full header (above brand & buttons, including AuraStrip)
        const double topStripBottom = std::max(6.0, brandTopDip - 1.0);
        pushDipRect(0.0, 0.0, safeRightDip, topStripBottom);

        // 2. Left window padding before BrandEasterEggHost
        pushDipRect(0.0, topStripBottom, brandLeftDip - 2.0, headerBottomDip);

        // 3. Full center drag region (covers StatusDot, StatusText, RamReadoutText & all open space)
        pushDipRect(brandRightDip + 4.0, 0.0, actionsLeftDip - 4.0, headerBottomDip);

        // 4. Gap between right header actions and system caption buttons (if any)
        pushDipRect(actionsRightDip + 4.0, 0.0, safeRightDip, headerBottomDip);

        if (rects.empty()) {
            pushDipRect(0.0, 0.0, std::max(64.0, safeRightDip), 8.0);
        }

        auto& cache = LastDragRectCache();
        if (const auto it = cache.find(hwnd); it != cache.end() && RectVectorsEqual(it->second, rects)) {
            return;
        }
        cache[hwnd] = rects;
        tb.SetDragRectangles(rects);
    } catch (...) {
        // Element may not yet be attached to visual tree; retried on Loaded/SizeChanged.
    }
}

void WindowPositioner::PositionPopoverSafely(
    HWND hwnd,
    winrt::Microsoft::UI::Windowing::AppWindow const& appWindow,
    int dipWidth,
    int dipHeight
) {
    if (!appWindow) {
        return;
    }

    POINT cursor{};
    HMONITOR monitor = nullptr;
    if (GetCursorPos(&cursor)) {
        monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    }
    if (monitor == nullptr && hwnd != nullptr) {
        monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    }

    RECT workArea{};
    bool hasWorkArea = false;
    if (monitor != nullptr) {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(monitor, &mi)) {
            workArea = mi.rcWork;
            hasWorkArea = true;
        }
    }
    if (!hasWorkArea) {
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
            workArea = RECT{ 0, 0, 1280, 800 };
        }
    }

    const UINT dpi = QueryMonitorDpi(monitor, hwnd);
    const int margin = ScaleDipToPx(16, dpi);
    const int workW = std::max(1, static_cast<int>(workArea.right - workArea.left));
    const int workH = std::max(1, static_cast<int>(workArea.bottom - workArea.top));

    const int maxW = std::max(ScaleDipToPx(kMinWindowWidthDip, dpi), workW - margin * 2);
    const int maxH = std::max(ScaleDipToPx(kMinWindowHeightDip, dpi), workH - margin * 2);

    const int widthPx = std::min(ScaleDipToPx(std::max(dipWidth, kMinWindowWidthDip), dpi), maxW);
    const int heightPx = std::min(ScaleDipToPx(std::max(dipHeight, kMinWindowHeightDip), dpi), maxH);

    // Launch centered horizontally and vertically inside the monitor work area.
    int targetX = static_cast<int>(workArea.left) + (workW - widthPx) / 2;
    int targetY = static_cast<int>(workArea.top) + (workH - heightPx) / 2;

    const int minX = static_cast<int>(workArea.left) + margin;
    const int maxX = std::max(minX, static_cast<int>(workArea.right) - widthPx - margin);
    const int minY = static_cast<int>(workArea.top) + margin;
    const int maxY = std::max(minY, static_cast<int>(workArea.bottom) - heightPx - margin);

    targetX = std::clamp(targetX, minX, maxX);
    targetY = std::clamp(targetY, minY, maxY);

    appWindow.MoveAndResize(winrt::Windows::Graphics::RectInt32{
        targetX,
        targetY,
        widthPx,
        heightPx
    });
}

} // namespace BusterVPN
