#include "pch.h"
#include "PonyCompanion.h"
#include "FfiBridge.h"
#include "ThemeManager.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace BusterVPN {

namespace {

// Fallback target visible body height for any unknown/custom pony folder
constexpr double kTargetBodyHeightDip = 96.0;
constexpr double kMinEmergencyMaxDimDip = 210.0;

// Minimum valid overlay canvas size (ignore 0/minimized layout passes)
constexpr double kMinValidBoundsDip = 100.0;
constexpr double kFallbackBoundsWidthDip = 908.0;
constexpr double kFallbackBoundsHeightDip = 592.0;

// Safe roaming bounds inside overlay canvas (below titlebar & caption buttons, above bottom edge)
constexpr double kMarginX = 16.0;
constexpr double kTitleBarSafeTopY = 54.0;
constexpr double kBottomMarginY = 26.0;
// Only autonomous motion reserves the IP strip and the wrapped split-tunnel warning.
constexpr double kWalkBottomInset = 156.0;

// Motion tuning (DIP/sec, integrated cleanly with monotonic dt on 60-240 Hz monitors)
constexpr double kWalkSpeedDipPerSec = 68.0;
constexpr double kFlySpeedDipPerSec = 96.0;
constexpr double kMaxFrameDtSec = 0.05;
constexpr double kDragThresholdDip = 5.0;

// Individually audited & calibrated per-pony sprite table for all 13 bundled ponies in assets/ponies/.
// Every state uses the pony's locked uniform pixel-art scale so body size and pixel density stay
// constant across stand/walk/special/sleep transitions, with exact bottomPadPx and centerXOffsetPx
// measured across animation frames for flush hoof-line anchoring and zero-jump horizontal flips.
const std::unordered_map<std::string, PonySpriteSpec>& MetricTable() {
    static const std::unordered_map<std::string, PonySpriteSpec> kTable = {
        // Regular mares (~93-99 DIP visible body height; hats/manes preserved naturally without shrinking torso)
        { "applejack",         { 1.16, 76.0, 96.0,
            {  88,  94,  0.0,  -9.0 }, {  88,  96,  2.0,  -8.0 }, { 246, 204, 12.0, -20.0 }, {  70,  90,  0.0,  +1.0 } } },
        { "dj-pon3",           { 1.14, 74.0, 94.0,
            {  88,  84,  0.0,  -4.0 }, {  90,  90,  2.0,  -2.0 }, { 106, 104,  0.0,  +4.0 }, {  88,  84,  0.0,  -4.0 } } },
        { "fluttershy",        { 1.20, 82.0, 94.0,
            { 102,  78,  0.0,   0.0 }, { 102,  86,  2.0,  +1.0 }, { 104,  90,  0.0,  -5.0 }, {  78,  78,  0.0,  -5.0 } } },
        { "pinkie-pie",        { 1.14, 80.0, 96.0,
            {  96,  86,  0.0, -11.0 }, {  94,  92,  2.0, -10.0 }, { 126,  84,  0.0, -13.0 }, {  96,  62,  0.0,  -5.0 } } },
        { "rainbow-dash",      { 1.16, 82.0, 95.0,
            {  98,  86,  0.0,  -4.0 }, {  98,  88,  2.0,  -3.0 }, { 100,  90,  0.0,  -6.0 }, { 106,  70,  0.0,  -1.0 } } },
        { "rarity",            { 1.16, 78.0, 95.0,
            {  92,  84,  0.0,  -2.0 }, {  92,  88,  2.0,  -1.0 }, {  92,  84,  0.0,  -2.0 }, {  76,  66,  0.0,  -3.0 } } },
        { "starlight-glimmer", { 1.10, 74.0, 98.0,
            {  78,  90,  0.0,  -5.0 }, {  78,  94,  0.0,  -4.0 }, { 108, 104,  0.0,   0.0 }, {  78,  90,  0.0,  -5.0 } } },
        { "sunset-shimmer",    { 1.14, 76.0, 96.0,
            {  86,  86,  0.0,  -9.0 }, {  88,  90,  0.0,  -9.0 }, { 154, 146, 24.0, -13.0 }, {  86,  86,  0.0,  -9.0 } } },
        { "trixie",            { 1.16, 80.0, 114.0,
            {  94, 110,  0.0,  +2.0 }, { 102, 114,  2.0,  +5.0 }, { 158, 130,  2.0,  +8.0 }, {  86, 106,  0.0,   0.0 } } },
        { "twilight-sparkle",  { 1.20, 82.0, 94.0,
            {  98,  80,  0.0,  -4.0 }, {  98,  84,  2.0,  -3.0 }, { 112,  92,  0.0, -11.0 }, { 132,  88,  0.0, +16.5 } } },

        // Royal Alicorns (regal progression: Cadance 114 DIP < Luna 122 DIP < Celestia 139 DIP hoof-to-horn)
        { "cadence",           { 1.14, 88.0, 114.0,
            { 114, 100,  0.0,  +2.0 }, { 116, 102,  0.0,  +5.0 }, { 116, 138,  0.0,  +2.0 }, { 114, 100,  0.0,  +2.0 } } },
        { "luna",              { 1.17, 94.0, 122.0,
            { 144, 128, 24.0, +19.0 }, { 144, 128, 24.0, +20.0 }, { 144, 140, 24.0, +23.0 }, { 144, 128, 24.0, +19.0 } } },
        { "celestia",          { 1.04, 98.0, 138.0,
            { 192, 140, 11.0, +30.0 }, { 192, 140, 11.0, +31.0 }, { 192, 158, 11.0, +33.0 }, { 192, 140, 11.0, +30.0 } } },
    };
    return kTable;
}

std::wstring ToWide(const std::string& utf8) {
    return Utf8ToWide(utf8);
}

int64_t QueryNowQpc() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

} // namespace

bool PonyCompanion::FacesRightByDefault(const std::string& ponyId) {
    // Visually verified first-frame facing direction for every sprite in assets/ponies/<id>/walk.gif.
    // All 13 bundled Desktop-Ponies walk sprites face right (+X) by default.
    if (ponyId == "applejack" ||
        ponyId == "cadence" ||
        ponyId == "celestia" ||
        ponyId == "dj-pon3" ||
        ponyId == "fluttershy" ||
        ponyId == "luna" ||
        ponyId == "pinkie-pie" ||
        ponyId == "rainbow-dash" ||
        ponyId == "rarity" ||
        ponyId == "starlight-glimmer" ||
        ponyId == "sunset-shimmer" ||
        ponyId == "trixie" ||
        ponyId == "twilight-sparkle") {
        return true;
    }
    return true;
}

PonySpriteLayout PonyCompanion::ComputeNormalizedLayout(
    const std::string& ponyId,
    PonyAnimState state,
    int pixelW,
    int pixelH,
    double maxCanvasHeight
) {
    const auto& table = MetricTable();
    const auto it = table.find(ponyId);

    const double safeCanvasH = (std::isfinite(maxCanvasHeight) && maxCanvasHeight >= kMinValidBoundsDip)
        ? maxCanvasHeight
        : kFallbackBoundsHeightDip;
    const double emergencyMaxH = std::max(kMinEmergencyMaxDimDip, safeCanvasH * 0.45);

    if (it != table.end()) {
        const auto& spec = it->second;
        const PonyStateMetrics* m = &spec.stand;
        switch (state) {
        case PonyAnimState::Walk:
            m = &spec.walk;
            break;
        case PonyAnimState::Special:
            m = &spec.special;
            break;
        case PonyAnimState::Sleep:
            m = &spec.sleep;
            break;
        case PonyAnimState::Stand:
        default:
            m = &spec.stand;
            break;
        }

        const double effW = static_cast<double>((pixelW > 0) ? pixelW : m->rawW);
        const double effH = static_cast<double>((pixelH > 0) ? pixelH : m->rawH);
        double scale = spec.scale;

        // Keep uniform pixel-art scale across all 4 states; only clamp if a huge special canvas exceeds 45% of window height.
        if (effH * scale > emergencyMaxH) {
            scale = emergencyMaxH / effH;
        }

        PonySpriteLayout out;
        out.renderW = std::round(std::max(40.0, effW * scale));
        out.renderH = std::round(std::max(40.0, effH * scale));
        out.hitboxW = std::round(spec.hitboxW);
        out.hitboxH = std::round(spec.hitboxH);
        // Compute invariant horizontal edge margin from stand silhouette so wide tails stay inside the
        // window and switching to a wide special.gif never pushes feetX_ sideways near edges.
        const double standReach = (static_cast<double>(spec.stand.rawW) * 0.5 +
            std::abs(spec.stand.centerXOffsetPx)) * spec.scale;
        out.safeHalfW = std::round(std::clamp(std::max(out.hitboxW * 0.5, standReach), 42.0, 124.0));
        out.footOffsetY = std::round(m->bottomPadPx * scale);
        out.visualCenterXOffset = std::round(m->centerXOffsetPx * scale);
        return out;
    }

    const double w = static_cast<double>(std::max(1, pixelW));
    const double h = static_cast<double>(std::max(1, pixelH));
    double scale = kTargetBodyHeightDip / h;
    if (h * scale > emergencyMaxH) {
        scale = emergencyMaxH / h;
    }
    PonySpriteLayout out;
    out.renderW = std::round(std::max(48.0, w * scale));
    out.renderH = std::round(std::max(48.0, h * scale));
    out.hitboxW = std::round(std::clamp(out.renderW, 64.0, 98.0));
    out.hitboxH = std::round(std::clamp(out.renderH, 76.0, 136.0));
    out.safeHalfW = std::round(std::clamp(out.renderW * 0.5, 42.0, 124.0));
    out.footOffsetY = 0.0;
    out.visualCenterXOffset = 0.0;
    return out;
}

PonyCompanion::PonyCompanion()
    : rng_(static_cast<unsigned int>(QueryNowQpc())),
      lastFrameTime_(std::chrono::steady_clock::now()) {
}

PonyCompanion::~PonyCompanion() {
    Stop();
}

const wchar_t* PonyCompanion::StateFileName(PonyAnimState state) {
    switch (state) {
    case PonyAnimState::Walk:
        return L"walk.gif";
    case PonyAnimState::Special:
        return L"special.gif";
    case PonyAnimState::Sleep:
        return L"sleep.gif";
    case PonyAnimState::Stand:
    default:
        return L"stand.gif";
    }
}

double PonyCompanion::CanvasWidth() const {
    if (overlayCanvas_) {
        const double w = overlayCanvas_.ActualWidth();
        if (std::isfinite(w) && w >= kMinValidBoundsDip) {
            return w;
        }
    }
    if (std::isfinite(boundsWidth_) && boundsWidth_ >= kMinValidBoundsDip) {
        return boundsWidth_;
    }
    return kFallbackBoundsWidthDip;
}

double PonyCompanion::CanvasHeight() const {
    if (overlayCanvas_) {
        const double h = overlayCanvas_.ActualHeight();
        if (std::isfinite(h) && h >= kMinValidBoundsDip) {
            return h;
        }
    }
    if (std::isfinite(boundsHeight_) && boundsHeight_ >= kMinValidBoundsDip) {
        return boundsHeight_;
    }
    return kFallbackBoundsHeightDip;
}

double PonyCompanion::MinFeetX() const {
    return kMarginX + layout_.safeHalfW;
}

double PonyCompanion::MaxFeetX() const {
    return std::max(MinFeetX(), CanvasWidth() - kMarginX - layout_.safeHalfW);
}

double PonyCompanion::MinFeetY() const {
    return kTitleBarSafeTopY + layout_.hitboxH;
}

double PonyCompanion::MaxFeetY() const {
    return std::max(MinFeetY(), CanvasHeight() - kBottomMarginY);
}

void PonyCompanion::Attach(
    winrt::Microsoft::UI::Xaml::Controls::Canvas const& overlayCanvas,
    winrt::Microsoft::UI::Dispatching::DispatcherQueue const& queue
) {
    Stop();
    overlayCanvas_ = overlayCanvas;
    queue_ = queue;
}

bool PonyCompanion::NeedsRenderingLoop() const {
    if (!isVisible_ || isPaused_ || isResizing_) {
        return false;
    }
    const bool activeWaypoint = !isDragging_ && hasWaypoint_ &&
        (animState_ == PonyAnimState::Walk || (animState_ == PonyAnimState::Special && canFly_));
    const bool activeHop = !isDragging_ && hopElapsedSec_ >= 0.0 && hopElapsedSec_ < hopDurationSec_;
    return activeWaypoint || activeHop || !particles_.empty();
}

void PonyCompanion::SyncRenderingHook() {
    if (NeedsRenderingLoop()) {
        HookRendering();
    } else {
        UnhookRendering();
    }
}

void PonyCompanion::HookRendering() {
    if (renderingHooked_ || !isVisible_ || isPaused_ || isResizing_) {
        return;
    }
    lastFrameTime_ = std::chrono::steady_clock::now();
    renderingToken_ = winrt::Microsoft::UI::Xaml::Media::CompositionTarget::Rendering(
        [this](auto const&, auto const&) {
            OnRenderFrame();
        }
    );
    renderingHooked_ = true;
}

void PonyCompanion::UnhookRendering() {
    if (!renderingHooked_) {
        return;
    }
    winrt::Microsoft::UI::Xaml::Media::CompositionTarget::Rendering(renderingToken_);
    renderingToken_ = {};
    renderingHooked_ = false;
}

void PonyCompanion::EnsureSpriteControl() {
    if (!overlayCanvas_ || spriteHost_) {
        return;
    }

    using namespace winrt::Microsoft::UI::Xaml;
    using namespace winrt::Microsoft::UI::Xaml::Controls;
    using namespace winrt::Microsoft::UI::Xaml::Input;
    using namespace winrt::Microsoft::UI::Xaml::Media;

    spriteTransform_ = CompositeTransform();

    spriteImage_ = Image();
    spriteImage_.Stretch(Stretch::Fill);
    spriteImage_.UseLayoutRounding(true);
    spriteImage_.IsHitTestVisible(false);

    // Compact transparent hitbox ensures only the visible pony body captures clicks/drags,
    // while empty canvas space and oversized special-effect padding stay 100% click-through.
    hitboxBorder_ = Border();
    hitboxBorder_.Background(SolidColorBrush(winrt::Windows::UI::Color{ 0, 0, 0, 0 }));
    hitboxBorder_.UseLayoutRounding(true);
    hitboxBorder_.IsHitTestVisible(true);

    // Unclipped Canvas host anchored ONCE at (0,0) with bottom-center hoof pivot (0.5, 1.0).
    // All per-frame motion and left/right flipping pivot around the pony's exact visual torso/hoof anchor.
    spriteHost_ = Canvas();
    spriteHost_.Background(nullptr);
    spriteHost_.UseLayoutRounding(true);
    spriteHost_.IsHitTestVisible(true);
    spriteHost_.RenderTransformOrigin(winrt::Windows::Foundation::Point{ 0.5f, 1.0f });
    spriteHost_.RenderTransform(spriteTransform_);
    Canvas::SetLeft(spriteHost_, 0.0);
    Canvas::SetTop(spriteHost_, 0.0);
    spriteHost_.Children().Append(spriteImage_);
    spriteHost_.Children().Append(hitboxBorder_);

    imageOpenedToken_ = spriteImage_.ImageOpened([this](auto const&, auto const&) {
        if (bitmap_ && !isPaused_) {
            ApplyNormalizedSpriteSize(bitmap_.PixelWidth(), bitmap_.PixelHeight());
            EnsureActiveGifPlaying();
        }
    });

    imageFailedToken_ = spriteImage_.ImageFailed([this](auto const&, auto const&) {
        if (!isPaused_ && !fallbackToStand_ && animState_ != PonyAnimState::Stand) {
            fallbackToStand_ = true;
            LoadCurrentSprite();
        }
    });

    pointerPressedToken_ = hitboxBorder_.PointerPressed(
        [this](auto const&, PointerRoutedEventArgs const& args) {
            OnPointerPressed(args);
        }
    );
    pointerMovedToken_ = hitboxBorder_.PointerMoved(
        [this](auto const&, PointerRoutedEventArgs const& args) {
            OnPointerMoved(args);
        }
    );
    pointerReleasedToken_ = hitboxBorder_.PointerReleased(
        [this](auto const&, PointerRoutedEventArgs const& args) {
            OnPointerFinished(args, false);
        }
    );
    pointerCanceledToken_ = hitboxBorder_.PointerCanceled(
        [this](auto const&, PointerRoutedEventArgs const& args) {
            OnPointerFinished(args, true);
        }
    );
    pointerCaptureLostToken_ = hitboxBorder_.PointerCaptureLost(
        [this](auto const&, PointerRoutedEventArgs const& args) {
            OnPointerFinished(args, true);
        }
    );

    ToolTipService::SetToolTip(
        hitboxBorder_,
        winrt::box_value(L"Нажмите, чтобы погладить · Перетащите куда угодно в окне")
    );
    overlayCanvas_.Children().Append(spriteHost_);
}

void PonyCompanion::ApplyNormalizedSpriteSize(int pixelW, int pixelH) {
    const PonyAnimState effState = fallbackToStand_ ? PonyAnimState::Stand : animState_;
    layout_ = ComputeNormalizedLayout(activePonyId_, effState, pixelW, pixelH, CanvasHeight());

    if (spriteImage_) {
        spriteImage_.Width(layout_.renderW);
        spriteImage_.Height(layout_.renderH);
        // Align visual torso center with spriteHost_ horizontal center so ScaleX=-1 flips in place
        // and wide tails/wings/cannons/beams never cause horizontal jumps across state changes.
        const double imageLeft = std::round((layout_.hitboxW - layout_.renderW) * 0.5 - layout_.visualCenterXOffset);
        // Shift transparent bottom padding below hitbox bottom edge so hooves sit flush on feetY_.
        const double imageTop = std::round((layout_.hitboxH - layout_.renderH) + layout_.footOffsetY);
        winrt::Microsoft::UI::Xaml::Controls::Canvas::SetLeft(spriteImage_, imageLeft);
        winrt::Microsoft::UI::Xaml::Controls::Canvas::SetTop(spriteImage_, imageTop);
    }
    if (hitboxBorder_) {
        hitboxBorder_.Width(layout_.hitboxW);
        hitboxBorder_.Height(layout_.hitboxH);
        winrt::Microsoft::UI::Xaml::Controls::Canvas::SetLeft(hitboxBorder_, 0.0);
        winrt::Microsoft::UI::Xaml::Controls::Canvas::SetTop(hitboxBorder_, 0.0);
    }
    if (spriteHost_) {
        spriteHost_.Width(layout_.hitboxW);
        spriteHost_.Height(layout_.hitboxH);
    }

    if (!positionInitialized_) {
        positionInitialized_ = true;
        feetX_ = std::clamp(CanvasWidth() * 0.28, MinFeetX(), MaxFeetX());
        feetY_ = std::max(MinFeetY(), CanvasHeight() - kWalkBottomInset);
        targetX_ = feetX_;
        targetY_ = feetY_;
    }

    ClampPositionToBounds();
    UpdateTransform();
}

void PonyCompanion::ClampPositionToBounds() {
    const double minX = MinFeetX();
    const double maxX = MaxFeetX();
    const double minY = MinFeetY();
    const double maxY = MaxFeetY();

    if (!std::isfinite(feetX_)) {
        feetX_ = (minX + maxX) * 0.5;
    }
    if (!std::isfinite(feetY_)) {
        feetY_ = maxY;
    }
    if (!std::isfinite(targetX_)) {
        targetX_ = feetX_;
    }
    if (!std::isfinite(targetY_)) {
        targetY_ = feetY_;
    }

    feetX_ = std::clamp(feetX_, minX, maxX);
    feetY_ = std::clamp(feetY_, minY, maxY);
    targetX_ = std::clamp(targetX_, minX, maxX);
    targetY_ = std::clamp(targetY_, minY, maxY);
}

void PonyCompanion::UpdateBounds(double width, double height) {
    if (!std::isfinite(width) || !std::isfinite(height) ||
        width < kMinValidBoundsDip || height < kMinValidBoundsDip) {
        return;
    }
    const bool heightChanged = std::abs(boundsHeight_ - height) >= 1.0;
    boundsWidth_ = width;
    boundsHeight_ = height;
    if (!isVisible_ || isPaused_) {
        return;
    }
    if (heightChanged && !activePonyId_.empty() && spriteImage_) {
        ApplyNormalizedSpriteSize(
            bitmap_ ? bitmap_.PixelWidth() : 0,
            bitmap_ ? bitmap_.PixelHeight() : 0
        );
        return;
    }
    ClampPositionToBounds();
    UpdateTransform();
}

void PonyCompanion::OnCanvasResized() {
    if (!overlayCanvas_) {
        return;
    }
    UpdateBounds(overlayCanvas_.ActualWidth(), overlayCanvas_.ActualHeight());
}

void PonyCompanion::OnPointerPressed(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args) {
    if (!isVisible_ || isPaused_ || !hitboxBorder_ || !overlayCanvas_) {
        return;
    }
    args.Handled(true);
    pointerDown_ = true;
    isDragging_ = false;
    capturedPointerId_ = args.Pointer().PointerId();
    pressCanvasPt_ = args.GetCurrentPoint(overlayCanvas_).Position();
    dragStartFeetX_ = feetX_;
    dragStartFeetY_ = feetY_;
    hitboxBorder_.CapturePointer(args.Pointer());
}

void PonyCompanion::OnPointerMoved(winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args) {
    if (!pointerDown_ || args.Pointer().PointerId() != capturedPointerId_ || !overlayCanvas_) {
        return;
    }
    args.Handled(true);
    const auto pt = args.GetCurrentPoint(overlayCanvas_).Position();
    const double dx = static_cast<double>(pt.X) - static_cast<double>(pressCanvasPt_.X);
    const double dy = static_cast<double>(pt.Y) - static_cast<double>(pressCanvasPt_.Y);

    if (!isDragging_) {
        if (std::hypot(dx, dy) <= kDragThresholdDip) {
            return;
        }
        isDragging_ = true;
        hasWaypoint_ = false;
        hopElapsedSec_ = -1.0;
        if (behaviorTimer_) {
            behaviorTimer_.Stop();
        }
        if (animState_ != PonyAnimState::Stand) {
            animState_ = PonyAnimState::Stand;
            fallbackToStand_ = false;
            LoadCurrentSprite();
        }
        SyncRenderingHook();
    }

    const double prevX = feetX_;
    feetX_ = std::clamp(dragStartFeetX_ + dx, MinFeetX(), MaxFeetX());
    feetY_ = std::clamp(dragStartFeetY_ + dy, MinFeetY(), MaxFeetY());
    targetX_ = feetX_;
    targetY_ = feetY_;

    if (feetX_ - prevX > 1.5) {
        direction_ = 1.0;
    } else if (prevX - feetX_ > 1.5) {
        direction_ = -1.0;
    }

    UpdateTransform();
}

void PonyCompanion::OnPointerFinished(
    winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args,
    bool canceled
) {
    if (!pointerDown_ || args.Pointer().PointerId() != capturedPointerId_) {
        return;
    }
    args.Handled(true);
    pointerDown_ = false;
    if (hitboxBorder_) {
        hitboxBorder_.ReleasePointerCapture(args.Pointer());
    }

    if (isDragging_) {
        isDragging_ = false;
        ClampPositionToBounds();
        targetX_ = feetX_;
        targetY_ = feetY_;
        hasWaypoint_ = false;
        if (canceled || isPaused_) {
            hopElapsedSec_ = -1.0;
            UpdateTransform();
            SyncRenderingHook();
            if (!isPaused_) {
                ScheduleNextBehavior(1800, 3600);
            }
            return;
        }
        // Stay right where placed (gentle 8px cushion settle instead of plummeting to bottom floor).
        hopDurationSec_ = 0.22;
        hopHeightDip_ = 8.0;
        hopElapsedSec_ = 0.0;
        UpdateTransform();
        SyncRenderingHook();
        ScheduleNextBehavior(3200, 6800);
        return;
    }

    if (!canceled && !isPaused_) {
        TriggerClickReaction();
    }
}

void PonyCompanion::SetActivePony(
    const std::string& ponyId,
    winrt::Windows::UI::Color accentColor,
    bool canFly,
    bool visible
) {
    accentColor_ = accentColor;
    canFly_ = canFly;

    if (!visible || ponyId.empty() || !overlayCanvas_ || !queue_) {
        isVisible_ = false;
        activePonyId_.clear();
        Stop();
        return;
    }

    const bool ponyChanged = (activePonyId_ != ponyId) || !isVisible_;
    activePonyId_ = ponyId;
    isVisible_ = true;

    EnsureSpriteControl();
    overlayCanvas_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);

    if (ponyChanged) {
        fallbackToStand_ = false;
        CancelTransientPhysicsAndDrag();
        ClearParticles();
        hasWaypoint_ = false;
        animState_ = PonyAnimState::Stand;
        if (!isPaused_) {
            PrewarmActivePonySprites();
            ApplyNormalizedSpriteSize(0, 0);
            LoadCurrentSprite();
        } else {
            ReleasePrewarmedSprites();
            if (spriteImage_) {
                spriteImage_.Source(nullptr);
            }
        }
    }

    if (!behaviorTimer_) {
        behaviorTimer_ = queue_.CreateTimer();
        behaviorToken_ = behaviorTimer_.Tick([this](auto const&, auto const&) {
            OnBehaviorTick();
        });
    }

    if (!isPaused_ && !isResizing_) {
        if (ponyChanged) {
            ScheduleNextBehavior(3200, 6800);
        }
        SyncRenderingHook();
    }
}

void PonyCompanion::SetResizing(bool resizing) {
    if (isResizing_ == resizing) {
        return;
    }
    isResizing_ = resizing;
    if (!isVisible_ || isPaused_) {
        return;
    }
    if (resizing) {
        if (behaviorTimer_) {
            behaviorTimer_.Stop();
        }
        UnhookRendering();
    } else {
        ClampPositionToBounds();
        UpdateTransform();
        ScheduleNextBehavior(3200, 6800);
        SyncRenderingHook();
    }
}

void PonyCompanion::ClearParticles() {
    if (overlayCanvas_) {
        for (auto& p : particles_) {
            if (p.element) {
                uint32_t idx = 0;
                if (overlayCanvas_.Children().IndexOf(p.element, idx)) {
                    overlayCanvas_.Children().RemoveAt(idx);
                }
            }
        }
    }
    particles_.clear();
}

void PonyCompanion::CancelTransientPhysicsAndDrag() {
    pointerDown_ = false;
    isDragging_ = false;
    capturedPointerId_ = 0;
    hopElapsedSec_ = -1.0;
    if (hitboxBorder_) {
        try {
            hitboxBorder_.ReleasePointerCaptures();
        } catch (...) {
        }
    }
}

void PonyCompanion::EnsureActiveGifPlaying() {
    if (isPaused_ || !isVisible_ || !bitmap_) {
        return;
    }
    try {
        if (bitmap_.IsAnimatedBitmap()) {
            bitmap_.Play();
        }
    } catch (...) {
    }
}

void PonyCompanion::SetPaused(bool paused) {
    if (isPaused_ == paused) {
        if (!paused && isVisible_) {
            // Even if already unpaused, ensure host visibility, bounds, and GIF playback are active.
            if (overlayCanvas_) {
                overlayCanvas_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
                const double w = overlayCanvas_.ActualWidth();
                const double h = overlayCanvas_.ActualHeight();
                if (std::isfinite(w) && std::isfinite(h) && w >= kMinValidBoundsDip && h >= kMinValidBoundsDip) {
                    boundsWidth_ = w;
                    boundsHeight_ = h;
                }
            }
            if (spriteHost_) {
                spriteHost_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
                spriteHost_.Opacity(1.0);
            }
            if (spriteImage_) {
                spriteImage_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
                spriteImage_.Opacity(1.0);
            }
            EnsureActiveGifPlaying();
            ClampPositionToBounds();
            UpdateTransform();
        }
        return;
    }

    isPaused_ = paused;
    if (!isVisible_) {
        if (paused) {
            ClearParticles();
            CancelTransientPhysicsAndDrag();
        }
        return;
    }

    if (paused) {
        if (behaviorTimer_) {
            behaviorTimer_.Stop();
        }
        UnhookRendering();
        CancelTransientPhysicsAndDrag();
        ClearParticles();

        // Cancel click-reaction special pose so restore never freezes on a finished click reaction.
        if (animState_ == PonyAnimState::Special && !hasWaypoint_) {
            animState_ = PonyAnimState::Stand;
        }

        // Stop & release decoded GIF frames while minimized/hidden to keep idle CPU at 0.0%.
        if (bitmap_) {
            try {
                if (bitmap_.IsAnimatedBitmap()) {
                    bitmap_.Stop();
                }
            } catch (...) {
            }
        }
        if (spriteImage_) {
            spriteImage_.Source(nullptr);
        }
        ReleasePrewarmedSprites();
    } else {
        lastFrameTime_ = std::chrono::steady_clock::now();

        if (overlayCanvas_) {
            overlayCanvas_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
            const double w = overlayCanvas_.ActualWidth();
            const double h = overlayCanvas_.ActualHeight();
            if (std::isfinite(w) && std::isfinite(h) && w >= kMinValidBoundsDip && h >= kMinValidBoundsDip) {
                boundsWidth_ = w;
                boundsHeight_ = h;
            }
        }
        EnsureSpriteControl();
        if (spriteHost_) {
            spriteHost_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
            spriteHost_.Opacity(1.0);
        }
        if (spriteImage_) {
            spriteImage_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
            spriteImage_.Opacity(1.0);
        }

        PrewarmActivePonySprites();
        LoadCurrentSprite();
        EnsureActiveGifPlaying();
        ClampPositionToBounds();
        UpdateTransform();
        if (hasWaypoint_) {
            ScheduleNextBehavior(3200, 6800);
        } else {
            ScheduleNextBehavior(1200, 2600);
        }
        SyncRenderingHook();
    }
}

void PonyCompanion::TriggerUnlockGreeting() {
    if (!isVisible_ || isPaused_) {
        return;
    }
    TriggerClickReaction();
}

void PonyCompanion::Detach() {
    // Stop also runs on theme changes. Release the canvas only at window teardown,
    // before XAML closes it and the destructors call Stop again.
    Stop();
    overlayCanvas_ = nullptr;
    queue_ = nullptr;
}

void PonyCompanion::Stop() {
    UnhookRendering();
    if (behaviorTimer_) {
        behaviorTimer_.Stop();
        if (behaviorToken_) {
            behaviorTimer_.Tick(behaviorToken_);
            behaviorToken_ = {};
        }
        behaviorTimer_ = nullptr;
    }
    if (spriteImage_) {
        if (imageFailedToken_) {
            spriteImage_.ImageFailed(imageFailedToken_);
            imageFailedToken_ = {};
        }
        if (imageOpenedToken_) {
            spriteImage_.ImageOpened(imageOpenedToken_);
            imageOpenedToken_ = {};
        }
        spriteImage_.Source(nullptr);
    }
    if (hitboxBorder_) {
        if (pointerPressedToken_) {
            hitboxBorder_.PointerPressed(pointerPressedToken_);
            pointerPressedToken_ = {};
        }
        if (pointerMovedToken_) {
            hitboxBorder_.PointerMoved(pointerMovedToken_);
            pointerMovedToken_ = {};
        }
        if (pointerReleasedToken_) {
            hitboxBorder_.PointerReleased(pointerReleasedToken_);
            pointerReleasedToken_ = {};
        }
        if (pointerCanceledToken_) {
            hitboxBorder_.PointerCanceled(pointerCanceledToken_);
            pointerCanceledToken_ = {};
        }
        if (pointerCaptureLostToken_) {
            hitboxBorder_.PointerCaptureLost(pointerCaptureLostToken_);
            pointerCaptureLostToken_ = {};
        }
    }
    if (spriteHost_) {
        spriteHost_.Children().Clear();
    }
    if (overlayCanvas_) {
        overlayCanvas_.Children().Clear();
        overlayCanvas_.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
    }
    particles_.clear();
    spriteHost_ = nullptr;
    hitboxBorder_ = nullptr;
    spriteImage_ = nullptr;
    spriteTransform_ = nullptr;
    ReleasePrewarmedSprites();
    pointerDown_ = false;
    isDragging_ = false;
    hasWaypoint_ = false;
    positionInitialized_ = false;
    hopElapsedSec_ = -1.0;
    isVisible_ = false;
}

void PonyCompanion::ReleasePrewarmedSprites() {
    for (auto& bmp : prewarmedBitmaps_) {
        bmp = nullptr;
    }
    prewarmedExists_ = { false, false, false, false };
    prewarmedPonyId_.clear();
    bitmap_ = nullptr;
}

void PonyCompanion::PrewarmActivePonySprites() {
    if (activePonyId_.empty()) {
        return;
    }
    if (prewarmedPonyId_ == activePonyId_ && prewarmedBitmaps_[0]) {
        return;
    }

    ReleasePrewarmedSprites();
    const std::wstring ponyWide = ToWide(activePonyId_);
    constexpr PonyAnimState states[4] = {
        PonyAnimState::Stand,
        PonyAnimState::Walk,
        PonyAnimState::Special,
        PonyAnimState::Sleep,
    };

    for (size_t i = 0; i < 4; ++i) {
        const std::wstring rel = L"ponies\\" + ponyWide + L"\\" + StateFileName(states[i]);
        const std::wstring fullPath = ThemeManager::ResolveLocalAssetPath(rel);
        if (!fullPath.empty()) {
            winrt::Microsoft::UI::Xaml::Media::Imaging::BitmapImage bmp;
            bmp.AutoPlay(true);
            bmp.UriSource(winrt::Windows::Foundation::Uri(winrt::hstring(fullPath)));
            prewarmedBitmaps_[i] = bmp;
            prewarmedExists_[i] = true;
        }
    }

    // Reuse stand.gif for any missing state (e.g., sleep.gif) so zero disk I/O occurs mid-animation.
    if (prewarmedBitmaps_[0]) {
        for (size_t i = 1; i < 4; ++i) {
            if (!prewarmedBitmaps_[i]) {
                prewarmedBitmaps_[i] = prewarmedBitmaps_[0];
            }
        }
    }
    prewarmedPonyId_ = activePonyId_;
}

void PonyCompanion::LoadCurrentSprite() {
    if (!spriteImage_ || activePonyId_.empty()) {
        return;
    }

    PrewarmActivePonySprites();
    const size_t rawIdx = static_cast<size_t>(animState_);
    if (rawIdx < prewarmedExists_.size() && !prewarmedExists_[rawIdx] && animState_ != PonyAnimState::Stand) {
        fallbackToStand_ = true;
    }
    const PonyAnimState targetState = fallbackToStand_ ? PonyAnimState::Stand : animState_;
    const size_t idx = static_cast<size_t>(targetState);
    auto chosen = (idx < prewarmedBitmaps_.size() && prewarmedBitmaps_[idx])
        ? prewarmedBitmaps_[idx]
        : prewarmedBitmaps_[0];
    if (!chosen) {
        return;
    }

    // Apply pre-measured layout immediately so there is zero frame flash on state transitions.
    ApplyNormalizedSpriteSize(0, 0);
    if (bitmap_ != chosen) {
        bitmap_ = chosen;
        spriteImage_.Source(bitmap_);
    }
    EnsureActiveGifPlaying();
}

void PonyCompanion::UpdateTransform() {
    if (!spriteHost_ || !spriteTransform_) {
        return;
    }

    ClampPositionToBounds();

    double hopOffset = 0.0;
    if (!isDragging_ && hopElapsedSec_ >= 0.0 && hopElapsedSec_ < hopDurationSec_) {
        const double t = hopElapsedSec_ / hopDurationSec_;
        hopOffset = -4.0 * hopHeightDip_ * t * (1.0 - t);
    }

    double bobOffset = 0.0;
    if (!isDragging_ && hasWaypoint_ && canFly_ &&
        (animState_ == PonyAnimState::Walk || animState_ == PonyAnimState::Special)) {
        bobOffset = std::sin(flightBobPhase_) * 4.5;
    }

    const double left = std::round(feetX_ - layout_.hitboxW * 0.5);
    const double top = std::round(feetY_ - layout_.hitboxH + hopOffset + bobOffset);

    const bool movingRight = (direction_ >= 0.0);
    const bool facesRight = FacesRightByDefault(activePonyId_);
    spriteTransform_.ScaleX((movingRight == facesRight) ? 1.0 : -1.0);
    spriteTransform_.ScaleY(isDragging_ ? 1.05 : 1.0);
    spriteTransform_.Rotation(isDragging_ ? (movingRight ? -5.0 : 5.0) : 0.0);
    spriteTransform_.TranslateX(left);
    spriteTransform_.TranslateY(top);
}

void PonyCompanion::PickNextWaypoint() {
    const double minX = MinFeetX();
    const double maxX = MaxFeetX();
    const double minY = MinFeetY();
    const double maxY = std::max(minY, CanvasHeight() - kWalkBottomInset);

    std::uniform_real_distribution<double> xDist(minX, maxX);
    std::uniform_real_distribution<double> yDist(minY, maxY);
    std::uniform_int_distribution<int> styleRoll(0, 99);

    const int roll = styleRoll(rng_);
    double nextX = xDist(rng_);
    double nextY = feetY_;

    if (roll < 35) {
        // Horizontal cruise along current elevation (feels natural where the user placed her).
        if (std::abs(nextX - feetX_) < 70.0) {
            nextX = (feetX_ < (minX + maxX) * 0.5) ? maxX - 24.0 : minX + 24.0;
        }
    } else if (roll < 85 || canFly_) {
        // Free 2D roam across the entire window (margins, cards, upper/lower zones).
        nextY = yDist(rng_);
    } else {
        // Gentle stroll along the bottom margin.
        nextY = maxY;
    }

    targetX_ = std::clamp(nextX, minX, maxX);
    targetY_ = std::clamp(nextY, minY, maxY);
    hasWaypoint_ = true;

    const double dx = targetX_ - feetX_;
    if (std::abs(dx) > 2.0) {
        direction_ = (dx >= 0.0) ? 1.0 : -1.0;
    }
}

void PonyCompanion::ScheduleNextBehavior(int minMs, int maxMs) {
    if (!behaviorTimer_ || !isVisible_ || isPaused_ || isDragging_) {
        return;
    }
    std::uniform_int_distribution<int> dist(minMs, maxMs);
    behaviorTimer_.Stop();
    behaviorTimer_.Interval(std::chrono::milliseconds(dist(rng_)));
    behaviorTimer_.Start();
}

void PonyCompanion::TriggerClickReaction() {
    if (!isVisible_ || isPaused_) {
        return;
    }
    fallbackToStand_ = false;
    hasWaypoint_ = false;
    animState_ = PonyAnimState::Special;
    hopDurationSec_ = 0.42;
    hopHeightDip_ = 22.0;
    hopElapsedSec_ = 0.0;
    LoadCurrentSprite();
    SpawnClickParticles();
    SyncRenderingHook();
    ScheduleNextBehavior(3800, 6200);
}

void PonyCompanion::SpawnClickParticles() {
    if (!overlayCanvas_) {
        return;
    }

    static constexpr const wchar_t* kGlyphs[] = { L"♥", L"✦", L"★", L"✧" };
    const winrt::Windows::UI::Color palette[] = {
        accentColor_,
        winrt::Windows::UI::Color{ 255, 0xF4, 0x72, 0xB6 },
        winrt::Windows::UI::Color{ 255, 0xFA, 0xCC, 0x15 },
        winrt::Windows::UI::Color{ 255, 0xC0, 0x84, 0xFC },
        winrt::Windows::UI::Color{ 255, 0x38, 0xBD, 0xF8 },
    };

    std::uniform_real_distribution<double> vxDist(-34.0, 34.0);
    std::uniform_real_distribution<double> vyDist(-62.0, -34.0);

    const double baseX = feetX_;
    const double baseY = std::max(kTitleBarSafeTopY, feetY_ - layout_.hitboxH);

    for (int i = 0; i < 6; ++i) {
        if (particles_.size() >= 18) {
            break;
        }
        winrt::Microsoft::UI::Xaml::Controls::TextBlock tb;
        tb.Text(kGlyphs[i % 4]);
        tb.FontSize(13.0);
        tb.IsHitTestVisible(false);
        tb.Foreground(winrt::Microsoft::UI::Xaml::Media::SolidColorBrush(palette[i % 5]));

        winrt::Microsoft::UI::Xaml::Media::TranslateTransform xform;
        xform.X(baseX + (i - 2.5) * 8.0);
        xform.Y(baseY);
        tb.RenderTransform(xform);
        winrt::Microsoft::UI::Xaml::Controls::Canvas::SetLeft(tb, 0.0);
        winrt::Microsoft::UI::Xaml::Controls::Canvas::SetTop(tb, 0.0);

        PonyParticle p;
        p.element = tb;
        p.transform = xform;
        p.x = baseX + (i - 2.5) * 8.0;
        p.y = baseY;
        p.vx = vxDist(rng_);
        p.vy = vyDist(rng_);
        p.ageSec = 0.0;
        p.maxAgeSec = 0.88;

        overlayCanvas_.Children().Append(tb);
        particles_.push_back(std::move(p));
    }
}

void PonyCompanion::OnBehaviorTick() {
    if (!isVisible_ || isPaused_ || isDragging_) {
        return;
    }

    std::uniform_int_distribution<int> rollDist(0, 99);
    const int roll = rollDist(rng_);
    PonyAnimState next = PonyAnimState::Stand;
    if (roll < 56) {
        next = PonyAnimState::Walk;
    } else if (roll < 76) {
        next = PonyAnimState::Stand;
    } else if (roll < 90) {
        next = PonyAnimState::Special;
    } else {
        next = (animState_ == PonyAnimState::Sleep) ? PonyAnimState::Walk : PonyAnimState::Sleep;
    }

    if (next == PonyAnimState::Walk || (next == PonyAnimState::Special && canFly_)) {
        PickNextWaypoint();
    } else {
        hasWaypoint_ = false;
    }

    fallbackToStand_ = false;
    animState_ = next;
    LoadCurrentSprite();
    SyncRenderingHook();
    ScheduleNextBehavior(3800, 7600);
}

void PonyCompanion::OnRenderFrame() {
    if (!isVisible_ || isPaused_ || isResizing_) {
        UnhookRendering();
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    const double rawDt = std::chrono::duration<double>(now - lastFrameTime_).count();
    lastFrameTime_ = now;
    const double dtSec = std::isfinite(rawDt) ? std::clamp(rawDt, 0.0, kMaxFrameDtSec) : 0.0;
    if (dtSec <= 0.0) {
        return;
    }

    bool needsTransformUpdate = false;

    if (!isDragging_ && hasWaypoint_ &&
        (animState_ == PonyAnimState::Walk || (animState_ == PonyAnimState::Special && canFly_))) {
        const double speed = (animState_ == PonyAnimState::Special && canFly_)
            ? kFlySpeedDipPerSec
            : kWalkSpeedDipPerSec;
        const double dx = targetX_ - feetX_;
        const double dy = targetY_ - feetY_;
        const double dist = std::hypot(dx, dy);

        if (dist <= 3.0) {
            feetX_ = targetX_;
            feetY_ = targetY_;
            hasWaypoint_ = false;
            if (animState_ == PonyAnimState::Walk) {
                animState_ = PonyAnimState::Stand;
                fallbackToStand_ = false;
                LoadCurrentSprite();
            }
        } else {
            const double step = std::min(dist, speed * dtSec);
            feetX_ += (dx / dist) * step;
            feetY_ += (dy / dist) * step;
            if (std::abs(dx) > 1.5) {
                direction_ = (dx >= 0.0) ? 1.0 : -1.0;
            }
            if (canFly_) {
                flightBobPhase_ += dtSec * 5.2;
            }
        }
        needsTransformUpdate = true;
    }

    if (hopElapsedSec_ >= 0.0) {
        hopElapsedSec_ += dtSec;
        if (hopElapsedSec_ >= hopDurationSec_) {
            hopElapsedSec_ = -1.0;
        }
        needsTransformUpdate = true;
    }

    if (needsTransformUpdate) {
        UpdateTransform();
    }

    if (!particles_.empty() && overlayCanvas_) {
        size_t i = 0;
        while (i < particles_.size()) {
            auto& p = particles_[i];
            p.ageSec += dtSec;
            if (p.ageSec >= p.maxAgeSec) {
                uint32_t idx = 0;
                if (overlayCanvas_.Children().IndexOf(p.element, idx)) {
                    overlayCanvas_.Children().RemoveAt(idx);
                }
                particles_.erase(particles_.begin() + static_cast<ptrdiff_t>(i));
                continue;
            }
            p.x += p.vx * dtSec;
            p.y += p.vy * dtSec;
            const double progress = p.ageSec / p.maxAgeSec;
            p.element.Opacity(std::max(0.0, 1.0 - progress));
            if (p.transform) {
                p.transform.X(p.x);
                p.transform.Y(p.y);
            }
            ++i;
        }
    }

    if (!NeedsRenderingLoop()) {
        UnhookRendering();
    }
}

} // namespace BusterVPN
