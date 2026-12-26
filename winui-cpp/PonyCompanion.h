#pragma once

#include <array>
#include <chrono>
#include <random>
#include <string>
#include <vector>

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.h>

namespace BusterVPN {

enum class PonyAnimState {
    Stand,
    Walk,
    Special,
    Sleep,
};

struct PonyParticle {
    winrt::Microsoft::UI::Xaml::Controls::TextBlock element{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::TranslateTransform transform{ nullptr };
    double x{ 0.0 };
    double y{ 0.0 };
    double vx{ 0.0 };
    double vy{ 0.0 };
    double ageSec{ 0.0 };
    double maxAgeSec{ 0.85 };
};

struct PonyStateMetrics {
    int rawW{ 96 };
    int rawH{ 86 };
    double bottomPadPx{ 0.0 };
    double centerXOffsetPx{ 0.0 };
};

struct PonySpriteSpec {
    double scale{ 1.15 };
    double hitboxW{ 76.0 };
    double hitboxH{ 94.0 };
    PonyStateMetrics stand;
    PonyStateMetrics walk;
    PonyStateMetrics special;
    PonyStateMetrics sleep;
};

struct PonySpriteLayout {
    double renderW{ 96.0 };
    double renderH{ 96.0 };
    double hitboxW{ 76.0 };
    double hitboxH{ 94.0 };
    double safeHalfW{ 48.0 };
    double footOffsetY{ 0.0 };
    double visualCenterXOffset{ 0.0 };
};

class PonyCompanion {
public:
    PonyCompanion();
    ~PonyCompanion();

    PonyCompanion(const PonyCompanion&) = delete;
    PonyCompanion& operator=(const PonyCompanion&) = delete;

    void Attach(
        winrt::Microsoft::UI::Xaml::Controls::Canvas const& overlayCanvas,
        winrt::Microsoft::UI::Dispatching::DispatcherQueue const& queue
    );

    void SetActivePony(
        const std::string& ponyId,
        winrt::Windows::UI::Color accentColor,
        bool canFly,
        bool visible
    );

    void OnCanvasResized();
    void UpdateBounds(double width, double height);
    void SetPaused(bool paused);
    void SetResizing(bool resizing);
    void TriggerUnlockGreeting();
    void Stop();
    void Detach();

    [[nodiscard]] bool IsDragging() const { return isDragging_; }
    [[nodiscard]] bool IsPaused() const { return isPaused_; }
    [[nodiscard]] bool IsRenderingHooked() const { return renderingHooked_; }
    [[nodiscard]] static bool FacesRightByDefault(const std::string& ponyId);
    [[nodiscard]] static PonySpriteLayout ComputeNormalizedLayout(
        const std::string& ponyId,
        PonyAnimState state,
        int pixelW,
        int pixelH,
        double maxCanvasHeight = 620.0
    );

private:
    winrt::Microsoft::UI::Xaml::Controls::Canvas overlayCanvas_{ nullptr };
    winrt::Microsoft::UI::Dispatching::DispatcherQueue queue_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Canvas spriteHost_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Border hitboxBorder_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Image spriteImage_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::CompositeTransform spriteTransform_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::Imaging::BitmapImage bitmap_{ nullptr };
    std::array<winrt::Microsoft::UI::Xaml::Media::Imaging::BitmapImage, 4> prewarmedBitmaps_{
        nullptr, nullptr, nullptr, nullptr
    };
    std::array<bool, 4> prewarmedExists_{ false, false, false, false };
    std::string prewarmedPonyId_;

    winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer behaviorTimer_{ nullptr };
    winrt::event_token behaviorToken_{};
    winrt::event_token renderingToken_{};
    bool renderingHooked_{ false };

    winrt::event_token imageFailedToken_{};
    winrt::event_token imageOpenedToken_{};
    winrt::event_token pointerPressedToken_{};
    winrt::event_token pointerMovedToken_{};
    winrt::event_token pointerReleasedToken_{};
    winrt::event_token pointerCanceledToken_{};
    winrt::event_token pointerCaptureLostToken_{};

    std::string activePonyId_;
    winrt::Windows::UI::Color accentColor_{ 255, 0xF4, 0x72, 0xB6 };
    bool canFly_{ false };
    bool isVisible_{ false };
    bool isPaused_{ false };
    bool isResizing_{ false };
    bool fallbackToStand_{ false };
    bool positionInitialized_{ false };

    // High-resolution monotonic timing for monitor-refresh-synced rendering (60-240 Hz)
    std::chrono::steady_clock::time_point lastFrameTime_{};
    double flightBobPhase_{ 0.0 };

    // Cached valid overlay canvas bounds (never overwritten with 0/minimized sizes)
    double boundsWidth_{ 0.0 };
    double boundsHeight_{ 0.0 };

    // Pointer click & free drag-and-drop state
    bool pointerDown_{ false };
    bool isDragging_{ false };
    uint32_t capturedPointerId_{ 0 };
    winrt::Windows::Foundation::Point pressCanvasPt_{ 0.0f, 0.0f };
    double dragStartFeetX_{ 0.0 };
    double dragStartFeetY_{ 0.0 };

    // 2D roaming anchor (feetX_, feetY_ = bottom-center hoof anchor in overlayCanvas_ DIPs)
    PonyAnimState animState_{ PonyAnimState::Stand };
    PonySpriteLayout layout_{};
    double feetX_{ 140.0 };
    double feetY_{ 520.0 };
    double targetX_{ 140.0 };
    double targetY_{ 520.0 };
    bool hasWaypoint_{ false };
    double direction_{ 1.0 };

    // Hop / gentle drop-settle arc (seconds)
    double hopElapsedSec_{ -1.0 };
    double hopDurationSec_{ 0.40 };
    double hopHeightDip_{ 22.0 };

    std::vector<PonyParticle> particles_;
    std::mt19937 rng_;

    void EnsureSpriteControl();
    [[nodiscard]] bool NeedsRenderingLoop() const;
    void SyncRenderingHook();
    void HookRendering();
    void UnhookRendering();
    void PrewarmActivePonySprites();
    void ReleasePrewarmedSprites();
    void LoadCurrentSprite();
    void EnsureActiveGifPlaying();
    void ClearParticles();
    void CancelTransientPhysicsAndDrag();
    void ApplyNormalizedSpriteSize(int pixelW, int pixelH);
    void ClampPositionToBounds();
    void UpdateTransform();
    void PickNextWaypoint();
    void ScheduleNextBehavior(int minMs = 3800, int maxMs = 7600);
    void TriggerClickReaction();
    void SpawnClickParticles();
    void OnBehaviorTick();
    void OnRenderFrame();
    void OnPointerPressed(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args);
    void OnPointerMoved(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args);
    void OnPointerFinished(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args, bool canceled);

    [[nodiscard]] double CanvasWidth() const;
    [[nodiscard]] double CanvasHeight() const;
    [[nodiscard]] double MinFeetX() const;
    [[nodiscard]] double MaxFeetX() const;
    [[nodiscard]] double MinFeetY() const;
    [[nodiscard]] double MaxFeetY() const;
    static const wchar_t* StateFileName(PonyAnimState state);
};

} // namespace BusterVPN
