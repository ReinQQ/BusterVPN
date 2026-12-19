#pragma once

#include <functional>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.h>

namespace BusterVPN {

// Restrained Fluent 60-240 Hz GPU motion system built strictly on Microsoft.UI.Composition.
// Animates exclusively Scale, Translation, Opacity, and RotationAngleInDegrees (zero layout thrash,
// zero hover text blur, zero bouncy overshoot). Honors Windows UISettings().AnimationsEnabled().
class MotionHelper final {
public:
    [[nodiscard]] static bool AreAnimationsEnabled();

    // Crisp understated tactile press-in (Scale 1.0 -> pressScale over 90ms ease-out,
    // 140ms critically-damped return; zero hover enlargement to avoid DirectWrite text blur).
    static void AttachTactilePress(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
        float pressScale = 0.985f
    );

    // Keeps center point aligned to element bounds on resize for rotation/scale animations.
    static void BindCenteredPivot(winrt::Microsoft::UI::Xaml::FrameworkElement const& element);

    // Critically-damped 180ms cubic-bezier sliding active pill across segmented controls.
    // Snaps synchronously with zero lag when instant == true (resize/maximize/restore/load).
    static void MoveSlidingPill(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& pill,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& targetButton,
        winrt::Microsoft::UI::Xaml::UIElement const& container,
        double pillBaseWidth,
        bool instant = false
    );

    // Cancel-safe 150ms GPU opacity fade + subtle 6 DIP upward settle for tab switches.
    static void AnimateTabEntrance(winrt::Microsoft::UI::Xaml::UIElement const& page);

    // Resets visual state cleanly when collapsing inactive tabs so fast clicks never stall.
    static void ResetElementVisual(winrt::Microsoft::UI::Xaml::UIElement const& element);

    // Restrained 160ms modal entrance (Opacity 0 -> 1, Scale 0.97 -> 1.0, Translation.Y 8 -> 0).
    static void ShowModalAnimated(
        winrt::Microsoft::UI::Xaml::UIElement const& backdropOverlay,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& modalCard
    );

    // Clean 130ms reverse modal exit collapsing backdropOverlay on completion (generation-safe).
    static void HideModalAnimated(
        winrt::Microsoft::UI::Xaml::UIElement const& backdropOverlay,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& modalCard
    );

    // Restrained 160ms toast entrance (Translation.Y 12 -> 0, Opacity 0 -> 1).
    static void ShowToastAnimated(winrt::Microsoft::UI::Xaml::FrameworkElement const& toast);

    // Clean 130ms toast exit collapsing Visibility on completion (generation-safe).
    static void HideToastAnimated(winrt::Microsoft::UI::Xaml::FrameworkElement const& toast);

    // Smooth 200ms GPU opacity crossfade of previous ambient theme gradient over new gradient.
    static void CrossfadeOverlay(winrt::Microsoft::UI::Xaml::UIElement const& crossfadeLayer);

    // Repeating GPU opacity breathing pulse for Connecting/Connected rings and status dot.
    static void SetAuraPulse(
        winrt::Microsoft::UI::Xaml::UIElement const& element,
        bool active,
        float minOpacity = 0.42f,
        double periodSec = 1.6
    );

    // Continuous GPU rotation (0 -> 360 deg, linear loop) around exact element center.
    static void StartSpin(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
        int periodMs = 720
    );

    // Finishes the current rotation smoothly to 360 deg (ease-out) and stops completely (0% idle CPU).
    static void StopSpinSmoothly(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
        bool immediate = false
    );

    // Smooth GPU opacity fade-in for updated text/values (e.g., fresh IP arrival or Eye mask toggle).
    static void PlayFadeSwap(
        winrt::Microsoft::UI::Xaml::UIElement const& element,
        float fromOpacity = 0.4f,
        int durationMs = 180
    );

    // Crisp 140ms scale + opacity micro-pop for compact icon feedback (e.g., Eye toggle).
    static void PlayMicroPop(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
        int durationMs = 140
    );

    // Smooth GPU opacity ramp (used for Hero connected gradient core crossfade & hover halo ramps).
    static void SetOpacitySmooth(
        winrt::Microsoft::UI::Xaml::UIElement const& element,
        float targetOpacity,
        int durationMs = 220
    );

    // Minimalist Connecting state GPU animation: single crisp 1.0s linear perimeter progress arc.
    static void SetHeroConnectingOrbit(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& orbitRing,
        bool active,
        bool immediate = false
    );

    // Restrained minimalist Hero Connect hover & press interactions:
    // - Hover: smooth 150ms border-color & subtle surface tint shift + 1.0 -> 1.04 scale on powerIcon ONLY.
    // - Press: crisp 80ms 0.96 press-in on button with 140ms critically damped return (zero overshoot).
    static void AttachHeroButtonInteractions(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& button,
        winrt::Microsoft::UI::Xaml::FrameworkElement const& powerIcon,
        winrt::Microsoft::UI::Xaml::UIElement const& hoverFill,
        winrt::Microsoft::UI::Xaml::UIElement const& hoverRim,
        std::function<bool()> canHoverRimFn
    );

    // Progressive 7-click Easter Egg tactile pulse + alternating playful tilt around logo center.
    static void PlayLogoClickPulse(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& logo,
        int clickCount
    );

    // Subtle 150ms pop-in for the "✨ N/7" counter pill.
    static void PlayCounterPillPop(winrt::Microsoft::UI::Xaml::FrameworkElement const& badge);

    // Click 7/7 celebration: smooth logo spin/glow pulse + 14 GPU-animated radial sparkle particles
    // automatically removed from burstCanvas on completion (zero lingering visual elements).
    static void PlayLogoUnlockCelebration(
        winrt::Microsoft::UI::Xaml::FrameworkElement const& logo,
        winrt::Microsoft::UI::Xaml::Controls::Canvas const& burstCanvas,
        winrt::Windows::UI::Color accentColor
    );

    // Releases internal ABI tracking state on window shutdown.
    static void ClearTracking();
};

} // namespace BusterVPN
