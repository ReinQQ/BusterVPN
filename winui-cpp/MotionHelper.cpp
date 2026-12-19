#include "pch.h"
#include "MotionHelper.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace BusterVPN {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::unordered_set<void*>& PulsingElements() {
    static std::unordered_set<void*> s_set;
    return s_set;
}

struct SpinState {
    std::chrono::steady_clock::time_point startedAt;
    int periodMs{ 720 };
};

std::unordered_map<void*, SpinState>& SpinningElements() {
    static std::unordered_map<void*, SpinState> s_map;
    return s_map;
}

std::unordered_map<void*, uint64_t>& TransitionGenerations() {
    static std::unordered_map<void*, uint64_t> s_map;
    return s_map;
}

uint64_t NextGeneration(winrt::Microsoft::UI::Xaml::UIElement const& el) {
    void* key = winrt::get_abi(el);
    auto& gen = TransitionGenerations()[key];
    return ++gen;
}

bool IsCurrentGeneration(winrt::Microsoft::UI::Xaml::UIElement const& el, uint64_t expected) {
    void* key = winrt::get_abi(el);
    auto& map = TransitionGenerations();
    const auto it = map.find(key);
    return it != map.end() && it->second == expected;
}

void UpdateCenterPoint(winrt::Microsoft::UI::Xaml::FrameworkElement const& el) {
    if (!el) {
        return;
    }
    const float w = static_cast<float>(el.ActualWidth());
    const float h = static_cast<float>(el.ActualHeight());
    if (w > 1.0f && h > 1.0f) {
        auto visual = winrt::Microsoft::UI::Xaml::Hosting::ElementCompositionPreview::GetElementVisual(el);
        visual.CenterPoint({ std::round(w * 0.5f), std::round(h * 0.5f), 0.0f });
    }
}

void StartEaseScale(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& el,
    float targetScale,
    int durationMs
) {
    if (!el || !MotionHelper::AreAnimationsEnabled()) {
        return;
    }
    UpdateCenterPoint(el);
    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto visual = ElementCompositionPreview::GetElementVisual(el);
    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });

    auto anim = compositor.CreateVector3KeyFrameAnimation();
    anim.InsertKeyFrame(1.0f, { targetScale, targetScale, 1.0f }, ease);
    anim.Duration(std::chrono::milliseconds(durationMs));
    visual.StartAnimation(L"Scale", anim);
}

} // namespace

bool MotionHelper::AreAnimationsEnabled() {
    try {
        static const winrt::Windows::UI::ViewManagement::UISettings settings{};
        return settings.AnimationsEnabled();
    } catch (...) {
        return true;
    }
}

void MotionHelper::BindCenteredPivot(winrt::Microsoft::UI::Xaml::FrameworkElement const& element) {
    if (!element) {
        return;
    }
    UpdateCenterPoint(element);
    auto weak = winrt::make_weak(element);
    element.SizeChanged([weak](auto const&, auto const&) {
        if (auto el = weak.get()) {
            UpdateCenterPoint(el);
        }
    });
}

void MotionHelper::AttachTactilePress(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
    float pressScale
) {
    if (!element) {
        return;
    }
    BindCenteredPivot(element);
    auto weak = winrt::make_weak(element);

    element.PointerPressed([weak, pressScale](auto const&, auto const&) {
        if (auto el = weak.get()) {
            StartEaseScale(el, pressScale, 90);
        }
    });
    element.PointerReleased([weak](auto const&, auto const&) {
        if (auto el = weak.get()) {
            StartEaseScale(el, 1.0f, 140);
        }
    });
    element.PointerExited([weak](auto const&, auto const&) {
        if (auto el = weak.get()) {
            StartEaseScale(el, 1.0f, 140);
        }
    });
    element.PointerCaptureLost([weak](auto const&, auto const&) {
        if (auto el = weak.get()) {
            StartEaseScale(el, 1.0f, 140);
        }
    });
}

void MotionHelper::MoveSlidingPill(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& pill,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& targetButton,
    winrt::Microsoft::UI::Xaml::UIElement const& container,
    double pillBaseWidth,
    bool instant
) {
    if (!pill || !targetButton || !container || pillBaseWidth <= 1.0) {
        return;
    }
    const double targetW = targetButton.ActualWidth();
    if (targetW <= 1.0) {
        return;
    }

    float targetX = 0.0f;
    try {
        auto transform = targetButton.TransformToVisual(container);
        const auto pt = transform.TransformPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
        targetX = pt.X;
    } catch (...) {
        return;
    }

    const double snappedW = std::max(1.0, std::round(targetW));
    const float snappedX = std::round(targetX);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    ElementCompositionPreview::SetIsTranslationEnabled(pill, true);
    auto visual = ElementCompositionPreview::GetElementVisual(pill);
    visual.CenterPoint({ 0.0f, 0.0f, 0.0f });

    // Capture the visual rendered width before updating layout Width so the GPU morph
    // always eases back to exact Scale = (1, 1, 1) at rest (prevents stretched/pixelated corners).
    const double prevLayoutW = (pill.ActualWidth() > 1.0)
        ? pill.ActualWidth()
        : (!std::isnan(pill.Width()) && pill.Width() > 1.0 ? pill.Width() : pillBaseWidth);
    const float currentScaleX = (visual.Scale().x > 0.05f && visual.Scale().x < 10.0f)
        ? visual.Scale().x
        : 1.0f;
    const double visualPrevW = prevLayoutW * static_cast<double>(currentScaleX);

    const double currentW = pill.Width();
    if (std::isnan(currentW) || std::abs(currentW - snappedW) > 0.25) {
        pill.Width(snappedW);
    }

    if (instant || !AreAnimationsEnabled()) {
        visual.StopAnimation(L"Translation");
        visual.StopAnimation(L"Scale");
        visual.Properties().InsertVector3(
            L"Translation",
            winrt::Windows::Foundation::Numerics::float3{ snappedX, 0.0f, 0.0f }
        );
        visual.Scale(winrt::Windows::Foundation::Numerics::float3{ 1.0f, 1.0f, 1.0f });
        return;
    }

    const float startScaleX = static_cast<float>(std::clamp(visualPrevW / snappedW, 0.35, 3.0));

    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });

    auto translateAnim = compositor.CreateVector3KeyFrameAnimation();
    translateAnim.InsertKeyFrame(1.0f, { snappedX, 0.0f, 0.0f }, ease);
    translateAnim.Duration(std::chrono::milliseconds(180));
    visual.StartAnimation(L"Translation", translateAnim);

    if (std::abs(startScaleX - 1.0f) > 0.005f) {
        auto scaleAnim = compositor.CreateVector3KeyFrameAnimation();
        scaleAnim.InsertKeyFrame(0.0f, { startScaleX, 1.0f, 1.0f });
        scaleAnim.InsertKeyFrame(1.0f, { 1.0f, 1.0f, 1.0f }, ease);
        scaleAnim.Duration(std::chrono::milliseconds(180));
        visual.StartAnimation(L"Scale", scaleAnim);
    } else {
        visual.StopAnimation(L"Scale");
        visual.Scale(winrt::Windows::Foundation::Numerics::float3{ 1.0f, 1.0f, 1.0f });
    }
}

void MotionHelper::AnimateTabEntrance(winrt::Microsoft::UI::Xaml::UIElement const& page) {
    if (!page) {
        return;
    }
    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    ElementCompositionPreview::SetIsTranslationEnabled(page, true);
    auto visual = ElementCompositionPreview::GetElementVisual(page);
    visual.StopAnimation(L"Opacity");
    visual.StopAnimation(L"Translation");

    if (!AreAnimationsEnabled()) {
        visual.Opacity(1.0f);
        visual.Properties().InsertVector3(L"Translation", { 0.0f, 0.0f, 0.0f });
        return;
    }

    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });

    auto fade = compositor.CreateScalarKeyFrameAnimation();
    fade.InsertKeyFrame(0.0f, 0.0f);
    fade.InsertKeyFrame(1.0f, 1.0f, ease);
    fade.Duration(std::chrono::milliseconds(150));
    visual.StartAnimation(L"Opacity", fade);

    auto slide = compositor.CreateScalarKeyFrameAnimation();
    slide.InsertKeyFrame(0.0f, 6.0f);
    slide.InsertKeyFrame(1.0f, 0.0f, ease);
    slide.Duration(std::chrono::milliseconds(150));
    visual.StartAnimation(L"Translation.Y", slide);
}

void MotionHelper::ResetElementVisual(winrt::Microsoft::UI::Xaml::UIElement const& element) {
    if (!element) {
        return;
    }
    using namespace winrt::Microsoft::UI::Xaml::Hosting;
    ElementCompositionPreview::SetIsTranslationEnabled(element, true);
    auto visual = ElementCompositionPreview::GetElementVisual(element);
    visual.StopAnimation(L"Opacity");
    visual.StopAnimation(L"Translation");
    visual.StopAnimation(L"Scale");
    visual.Opacity(1.0f);
    visual.Scale({ 1.0f, 1.0f, 1.0f });
    visual.Properties().InsertVector3(L"Translation", { 0.0f, 0.0f, 0.0f });
}

void MotionHelper::ShowModalAnimated(
    winrt::Microsoft::UI::Xaml::UIElement const& backdropOverlay,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& modalCard
) {
    if (!backdropOverlay || !modalCard) {
        return;
    }
    NextGeneration(backdropOverlay);
    backdropOverlay.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto bgVisual = ElementCompositionPreview::GetElementVisual(backdropOverlay);
    ElementCompositionPreview::SetIsTranslationEnabled(modalCard, true);
    auto cardVisual = ElementCompositionPreview::GetElementVisual(modalCard);
    bgVisual.StopAnimation(L"Opacity");
    cardVisual.StopAnimation(L"Opacity");
    cardVisual.StopAnimation(L"Scale");
    cardVisual.StopAnimation(L"Translation");

    if (!AreAnimationsEnabled()) {
        bgVisual.Opacity(1.0f);
        cardVisual.Opacity(1.0f);
        cardVisual.Scale({ 1.0f, 1.0f, 1.0f });
        cardVisual.Properties().InsertVector3(L"Translation", { 0.0f, 0.0f, 0.0f });
        return;
    }

    UpdateCenterPoint(modalCard);
    auto compositor = bgVisual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });

    auto bgFade = compositor.CreateScalarKeyFrameAnimation();
    bgFade.InsertKeyFrame(0.0f, 0.0f);
    bgFade.InsertKeyFrame(1.0f, 1.0f, ease);
    bgFade.Duration(std::chrono::milliseconds(160));
    bgVisual.StartAnimation(L"Opacity", bgFade);

    auto cardFade = compositor.CreateScalarKeyFrameAnimation();
    cardFade.InsertKeyFrame(0.0f, 0.0f);
    cardFade.InsertKeyFrame(1.0f, 1.0f, ease);
    cardFade.Duration(std::chrono::milliseconds(160));
    cardVisual.StartAnimation(L"Opacity", cardFade);

    auto cardScale = compositor.CreateVector3KeyFrameAnimation();
    cardScale.InsertKeyFrame(0.0f, { 0.97f, 0.97f, 1.0f });
    cardScale.InsertKeyFrame(1.0f, { 1.0f, 1.0f, 1.0f }, ease);
    cardScale.Duration(std::chrono::milliseconds(160));
    cardVisual.StartAnimation(L"Scale", cardScale);

    auto cardSlide = compositor.CreateScalarKeyFrameAnimation();
    cardSlide.InsertKeyFrame(0.0f, 8.0f);
    cardSlide.InsertKeyFrame(1.0f, 0.0f, ease);
    cardSlide.Duration(std::chrono::milliseconds(160));
    cardVisual.StartAnimation(L"Translation.Y", cardSlide);
}

void MotionHelper::HideModalAnimated(
    winrt::Microsoft::UI::Xaml::UIElement const& backdropOverlay,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& modalCard
) {
    if (!backdropOverlay || !modalCard) {
        return;
    }
    if (backdropOverlay.Visibility() != winrt::Microsoft::UI::Xaml::Visibility::Visible) {
        return;
    }

    const uint64_t gen = NextGeneration(backdropOverlay);
    if (!AreAnimationsEnabled()) {
        backdropOverlay.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
        ResetElementVisual(backdropOverlay);
        ResetElementVisual(modalCard);
        return;
    }

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto bgVisual = ElementCompositionPreview::GetElementVisual(backdropOverlay);
    ElementCompositionPreview::SetIsTranslationEnabled(modalCard, true);
    auto cardVisual = ElementCompositionPreview::GetElementVisual(modalCard);
    UpdateCenterPoint(modalCard);
    auto compositor = bgVisual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.4f, 0.0f }, { 1.0f, 1.0f });

    auto batch = compositor.CreateScopedBatch(CompositionBatchTypes::Animation);
    auto bgFade = compositor.CreateScalarKeyFrameAnimation();
    bgFade.InsertKeyFrame(1.0f, 0.0f, ease);
    bgFade.Duration(std::chrono::milliseconds(130));
    bgVisual.StartAnimation(L"Opacity", bgFade);

    auto cardFade = compositor.CreateScalarKeyFrameAnimation();
    cardFade.InsertKeyFrame(1.0f, 0.0f, ease);
    cardFade.Duration(std::chrono::milliseconds(130));
    cardVisual.StartAnimation(L"Opacity", cardFade);

    auto cardScale = compositor.CreateVector3KeyFrameAnimation();
    cardScale.InsertKeyFrame(1.0f, { 0.97f, 0.97f, 1.0f }, ease);
    cardScale.Duration(std::chrono::milliseconds(130));
    cardVisual.StartAnimation(L"Scale", cardScale);

    auto cardSlide = compositor.CreateScalarKeyFrameAnimation();
    cardSlide.InsertKeyFrame(1.0f, 6.0f, ease);
    cardSlide.Duration(std::chrono::milliseconds(130));
    cardVisual.StartAnimation(L"Translation.Y", cardSlide);

    auto weakOverlay = winrt::make_weak(backdropOverlay);
    auto weakCard = winrt::make_weak(modalCard);
    batch.Completed([weakOverlay, weakCard, gen](auto const&, auto const&) {
        if (auto ov = weakOverlay.get()) {
            if (!IsCurrentGeneration(ov, gen)) {
                return;
            }
            ov.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
            ResetElementVisual(ov);
            if (auto card = weakCard.get()) {
                ResetElementVisual(card);
            }
        }
    });
    batch.End();
}

void MotionHelper::ShowToastAnimated(winrt::Microsoft::UI::Xaml::FrameworkElement const& toast) {
    if (!toast) {
        return;
    }
    NextGeneration(toast);
    toast.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    ElementCompositionPreview::SetIsTranslationEnabled(toast, true);
    auto visual = ElementCompositionPreview::GetElementVisual(toast);
    visual.StopAnimation(L"Opacity");
    visual.StopAnimation(L"Translation");

    if (!AreAnimationsEnabled()) {
        visual.Opacity(1.0f);
        visual.Properties().InsertVector3(L"Translation", { 0.0f, 0.0f, 0.0f });
        return;
    }

    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });

    auto fade = compositor.CreateScalarKeyFrameAnimation();
    fade.InsertKeyFrame(0.0f, 0.0f);
    fade.InsertKeyFrame(1.0f, 1.0f, ease);
    fade.Duration(std::chrono::milliseconds(160));
    visual.StartAnimation(L"Opacity", fade);

    auto slide = compositor.CreateScalarKeyFrameAnimation();
    slide.InsertKeyFrame(0.0f, 12.0f);
    slide.InsertKeyFrame(1.0f, 0.0f, ease);
    slide.Duration(std::chrono::milliseconds(160));
    visual.StartAnimation(L"Translation.Y", slide);
}

void MotionHelper::HideToastAnimated(winrt::Microsoft::UI::Xaml::FrameworkElement const& toast) {
    if (!toast || toast.Visibility() != winrt::Microsoft::UI::Xaml::Visibility::Visible) {
        return;
    }
    const uint64_t gen = NextGeneration(toast);
    if (!AreAnimationsEnabled()) {
        toast.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
        ResetElementVisual(toast);
        return;
    }

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    ElementCompositionPreview::SetIsTranslationEnabled(toast, true);
    auto visual = ElementCompositionPreview::GetElementVisual(toast);
    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.4f, 0.0f }, { 1.0f, 1.0f });

    auto batch = compositor.CreateScopedBatch(CompositionBatchTypes::Animation);
    auto fade = compositor.CreateScalarKeyFrameAnimation();
    fade.InsertKeyFrame(1.0f, 0.0f, ease);
    fade.Duration(std::chrono::milliseconds(130));
    visual.StartAnimation(L"Opacity", fade);

    auto slide = compositor.CreateScalarKeyFrameAnimation();
    slide.InsertKeyFrame(1.0f, 10.0f, ease);
    slide.Duration(std::chrono::milliseconds(130));
    visual.StartAnimation(L"Translation.Y", slide);

    auto weakToast = winrt::make_weak(toast);
    batch.Completed([weakToast, gen](auto const&, auto const&) {
        if (auto t = weakToast.get()) {
            if (!IsCurrentGeneration(t, gen)) {
                return;
            }
            t.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
            ResetElementVisual(t);
        }
    });
    batch.End();
}

void MotionHelper::CrossfadeOverlay(winrt::Microsoft::UI::Xaml::UIElement const& crossfadeLayer) {
    if (!crossfadeLayer) {
        return;
    }
    const uint64_t gen = NextGeneration(crossfadeLayer);
    if (!AreAnimationsEnabled()) {
        crossfadeLayer.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
        return;
    }

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    crossfadeLayer.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
    auto visual = ElementCompositionPreview::GetElementVisual(crossfadeLayer);
    visual.StopAnimation(L"Opacity");
    visual.Opacity(1.0f);

    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.25f, 0.1f }, { 0.25f, 1.0f });

    auto batch = compositor.CreateScopedBatch(CompositionBatchTypes::Animation);
    auto fade = compositor.CreateScalarKeyFrameAnimation();
    fade.InsertKeyFrame(0.0f, 1.0f);
    fade.InsertKeyFrame(1.0f, 0.0f, ease);
    fade.Duration(std::chrono::milliseconds(200));
    visual.StartAnimation(L"Opacity", fade);

    auto weakLayer = winrt::make_weak(crossfadeLayer);
    batch.Completed([weakLayer, gen](auto const&, auto const&) {
        if (auto layer = weakLayer.get()) {
            if (!IsCurrentGeneration(layer, gen)) {
                return;
            }
            layer.Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
            auto v = ElementCompositionPreview::GetElementVisual(layer);
            v.Opacity(1.0f);
        }
    });
    batch.End();
}

void MotionHelper::SetAuraPulse(
    winrt::Microsoft::UI::Xaml::UIElement const& element,
    bool active,
    float minOpacity,
    double periodSec
) {
    if (!element) {
        return;
    }
    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto& pulsing = PulsingElements();
    void* key = winrt::get_abi(element);
    auto visual = ElementCompositionPreview::GetElementVisual(element);

    if (!active || !AreAnimationsEnabled()) {
        if (pulsing.erase(key) > 0) {
            visual.StopAnimation(L"Opacity");
            visual.Opacity(1.0f);
        }
        return;
    }

    if (pulsing.find(key) != pulsing.end()) {
        return;
    }
    pulsing.insert(key);

    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.4f, 0.0f }, { 0.2f, 1.0f });
    auto pulse = compositor.CreateScalarKeyFrameAnimation();
    pulse.InsertKeyFrame(0.0f, 1.0f);
    pulse.InsertKeyFrame(0.5f, minOpacity, ease);
    pulse.InsertKeyFrame(1.0f, 1.0f, ease);
    pulse.Duration(std::chrono::milliseconds(static_cast<int>(periodSec * 1000.0)));
    pulse.IterationBehavior(AnimationIterationBehavior::Forever);
    visual.StartAnimation(L"Opacity", pulse);
}

void MotionHelper::StartSpin(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
    int periodMs
) {
    if (!element) {
        return;
    }
    const int safePeriod = std::max(180, periodMs);
    NextGeneration(element);

    auto& spinning = SpinningElements();
    void* key = winrt::get_abi(element);
    if (spinning.find(key) != spinning.end()) {
        return;
    }
    spinning[key] = SpinState{ std::chrono::steady_clock::now(), safePeriod };

    if (!AreAnimationsEnabled()) {
        return;
    }

    UpdateCenterPoint(element);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto visual = ElementCompositionPreview::GetElementVisual(element);
    auto compositor = visual.Compositor();
    auto linear = compositor.CreateLinearEasingFunction();

    auto spin = compositor.CreateScalarKeyFrameAnimation();
    spin.InsertKeyFrame(0.0f, 0.0f);
    spin.InsertKeyFrame(1.0f, 360.0f, linear);
    spin.Duration(std::chrono::milliseconds(safePeriod));
    spin.IterationBehavior(AnimationIterationBehavior::Forever);
    visual.StartAnimation(L"RotationAngleInDegrees", spin);
}

void MotionHelper::StopSpinSmoothly(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
    bool immediate
) {
    if (!element) {
        return;
    }
    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto& spinning = SpinningElements();
    void* key = winrt::get_abi(element);
    const auto it = spinning.find(key);
    if (it == spinning.end()) {
        if (immediate) {
            auto visual = ElementCompositionPreview::GetElementVisual(element);
            visual.StopAnimation(L"RotationAngleInDegrees");
            visual.RotationAngleInDegrees(0.0f);
        }
        return;
    }

    const SpinState state = it->second;
    spinning.erase(it);

    const uint64_t gen = NextGeneration(element);
    auto visual = ElementCompositionPreview::GetElementVisual(element);
    if (immediate || !AreAnimationsEnabled()) {
        visual.StopAnimation(L"RotationAngleInDegrees");
        visual.RotationAngleInDegrees(0.0f);
        return;
    }

    UpdateCenterPoint(element);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - state.startedAt
    ).count();
    const double period = static_cast<double>(std::max(180, state.periodMs));
    const double phase = std::fmod(static_cast<double>(std::max<long long>(0, elapsedMs)), period) / period;
    const float currentDeg = static_cast<float>(phase * 360.0);
    const float remainingDeg = std::max(10.0f, 360.0f - currentDeg);
    const int finishMs = std::clamp(
        static_cast<int>(std::lround((static_cast<double>(remainingDeg) / 360.0) * period * 1.15)),
        140,
        480
    );

    auto compositor = visual.Compositor();
    auto easeOut = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });
    auto batch = compositor.CreateScopedBatch(CompositionBatchTypes::Animation);

    auto settle = compositor.CreateScalarKeyFrameAnimation();
    settle.InsertKeyFrame(0.0f, currentDeg);
    settle.InsertKeyFrame(1.0f, 360.0f, easeOut);
    settle.Duration(std::chrono::milliseconds(finishMs));
    visual.StartAnimation(L"RotationAngleInDegrees", settle);

    auto weakEl = winrt::make_weak(element);
    batch.Completed([weakEl, gen](auto const&, auto const&) {
        if (auto el = weakEl.get()) {
            if (!IsCurrentGeneration(el, gen)) {
                return;
            }
            auto v = ElementCompositionPreview::GetElementVisual(el);
            v.StopAnimation(L"RotationAngleInDegrees");
            v.RotationAngleInDegrees(0.0f);
        }
    });
    batch.End();
}

void MotionHelper::PlayFadeSwap(
    winrt::Microsoft::UI::Xaml::UIElement const& element,
    float fromOpacity,
    int durationMs
) {
    if (!element) {
        return;
    }
    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto visual = ElementCompositionPreview::GetElementVisual(element);
    if (!AreAnimationsEnabled()) {
        visual.StopAnimation(L"Opacity");
        visual.Opacity(1.0f);
        return;
    }

    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });
    auto fade = compositor.CreateScalarKeyFrameAnimation();
    fade.InsertKeyFrame(0.0f, std::clamp(fromOpacity, 0.0f, 1.0f));
    fade.InsertKeyFrame(1.0f, 1.0f, ease);
    fade.Duration(std::chrono::milliseconds(std::max(60, durationMs)));
    visual.StartAnimation(L"Opacity", fade);
}

void MotionHelper::PlayMicroPop(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& element,
    int durationMs
) {
    if (!element || !AreAnimationsEnabled()) {
        return;
    }
    UpdateCenterPoint(element);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto visual = ElementCompositionPreview::GetElementVisual(element);
    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });
    const int safeDur = std::max(80, durationMs);

    auto scale = compositor.CreateVector3KeyFrameAnimation();
    scale.InsertKeyFrame(0.0f, { 0.84f, 0.84f, 1.0f });
    scale.InsertKeyFrame(1.0f, { 1.0f, 1.0f, 1.0f }, ease);
    scale.Duration(std::chrono::milliseconds(safeDur));
    visual.StartAnimation(L"Scale", scale);

    auto fade = compositor.CreateScalarKeyFrameAnimation();
    fade.InsertKeyFrame(0.0f, 0.55f);
    fade.InsertKeyFrame(1.0f, 1.0f, ease);
    fade.Duration(std::chrono::milliseconds(safeDur));
    visual.StartAnimation(L"Opacity", fade);
}

void MotionHelper::SetOpacitySmooth(
    winrt::Microsoft::UI::Xaml::UIElement const& element,
    float targetOpacity,
    int durationMs
) {
    if (!element) {
        return;
    }
    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    const float clamped = std::clamp(targetOpacity, 0.0f, 1.0f);
    if (clamped > 0.0f && element.Opacity() < 1.0) {
        element.Opacity(1.0);
    }
    auto visual = ElementCompositionPreview::GetElementVisual(element);
    if (!AreAnimationsEnabled() || durationMs <= 0) {
        visual.StopAnimation(L"Opacity");
        visual.Opacity(clamped);
        return;
    }

    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.25f, 0.1f }, { 0.25f, 1.0f });
    auto fade = compositor.CreateScalarKeyFrameAnimation();
    fade.InsertKeyFrame(1.0f, clamped, ease);
    fade.Duration(std::chrono::milliseconds(durationMs));
    visual.StartAnimation(L"Opacity", fade);
}

void MotionHelper::SetHeroConnectingOrbit(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& orbitRing,
    bool active,
    bool immediate
) {
    if (!orbitRing) {
        return;
    }
    if (active) {
        SetOpacitySmooth(orbitRing, 1.0f, immediate ? 0 : 160);
        StartSpin(orbitRing, 1000);
    } else {
        StopSpinSmoothly(orbitRing, true);
        SetOpacitySmooth(orbitRing, 0.0f, immediate ? 0 : 140);
    }
}

void MotionHelper::AttachHeroButtonInteractions(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& button,
    winrt::Microsoft::UI::Xaml::FrameworkElement const& powerIcon,
    winrt::Microsoft::UI::Xaml::UIElement const& hoverFill,
    winrt::Microsoft::UI::Xaml::UIElement const& hoverRim,
    std::function<bool()> canHoverRimFn
) {
    if (!button) {
        return;
    }
    BindCenteredPivot(button);
    if (powerIcon) {
        BindCenteredPivot(powerIcon);
    }

    auto weakBtn = winrt::make_weak(button);
    auto weakIcon = winrt::make_weak(powerIcon);
    auto weakFill = winrt::make_weak(hoverFill);
    auto weakRim = winrt::make_weak(hoverRim);

    button.PointerEntered([weakIcon, weakFill, weakRim, canHoverRimFn](auto const&, auto const&) {
        if (auto icon = weakIcon.get()) {
            StartEaseScale(icon, 1.04f, 150);
        }
        if (auto fill = weakFill.get()) {
            SetOpacitySmooth(fill, 1.0f, 150);
        }
        if (canHoverRimFn && canHoverRimFn()) {
            if (auto rim = weakRim.get()) {
                SetOpacitySmooth(rim, 1.0f, 150);
            }
        }
    });

    auto onExit = [weakBtn, weakIcon, weakFill, weakRim](auto const&, auto const&) {
        if (auto btn = weakBtn.get()) {
            StartEaseScale(btn, 1.0f, 140);
        }
        if (auto icon = weakIcon.get()) {
            StartEaseScale(icon, 1.0f, 150);
        }
        if (auto fill = weakFill.get()) {
            SetOpacitySmooth(fill, 0.0f, 150);
        }
        if (auto rim = weakRim.get()) {
            SetOpacitySmooth(rim, 0.0f, 150);
        }
    };

    button.PointerExited(onExit);
    button.PointerCaptureLost([weakBtn, weakIcon, weakFill, weakRim](auto const&, auto const&) {
        if (auto btn = weakBtn.get()) {
            StartEaseScale(btn, 1.0f, 140);
        }
        if (auto icon = weakIcon.get()) {
            StartEaseScale(icon, 1.0f, 150);
        }
        if (auto fill = weakFill.get()) {
            SetOpacitySmooth(fill, 0.0f, 150);
        }
        if (auto rim = weakRim.get()) {
            SetOpacitySmooth(rim, 0.0f, 150);
        }
    });

    button.PointerPressed([weakBtn, weakIcon](auto const&, auto const&) {
        if (auto btn = weakBtn.get()) {
            StartEaseScale(btn, 0.96f, 80);
        }
        if (auto icon = weakIcon.get()) {
            StartEaseScale(icon, 0.98f, 80);
        }
    });

    button.PointerReleased([weakBtn, weakIcon](auto const&, auto const&) {
        if (auto btn = weakBtn.get()) {
            StartEaseScale(btn, 1.0f, 140);
        }
        if (auto icon = weakIcon.get()) {
            StartEaseScale(icon, 1.04f, 140);
        }
    });
}

void MotionHelper::PlayLogoClickPulse(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& logo,
    int clickCount
) {
    if (!logo || !AreAnimationsEnabled()) {
        return;
    }
    UpdateCenterPoint(logo);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto visual = ElementCompositionPreview::GetElementVisual(logo);
    auto compositor = visual.Compositor();
    auto easeOut = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });

    // Alternating playful tilt: ±6° on clicks 1-3, ramping smoothly up to ±10° on clicks 4-6.
    const float sign = (clickCount % 2 == 1) ? 1.0f : -1.0f;
    float tiltDeg = 6.0f;
    if (clickCount == 4) tiltDeg = 8.0f;
    else if (clickCount == 5) tiltDeg = 9.0f;
    else if (clickCount >= 6) tiltDeg = 10.0f;

    auto scaleAnim = compositor.CreateVector3KeyFrameAnimation();
    scaleAnim.InsertKeyFrame(0.0f, { 1.0f, 1.0f, 1.0f });
    scaleAnim.InsertKeyFrame(0.38f, { 1.14f, 1.14f, 1.0f }, easeOut);
    scaleAnim.InsertKeyFrame(1.0f, { 1.0f, 1.0f, 1.0f }, easeOut);
    scaleAnim.Duration(std::chrono::milliseconds(180));
    visual.StartAnimation(L"Scale", scaleAnim);

    auto rotAnim = compositor.CreateScalarKeyFrameAnimation();
    rotAnim.InsertKeyFrame(0.0f, 0.0f);
    rotAnim.InsertKeyFrame(0.40f, sign * tiltDeg, easeOut);
    rotAnim.InsertKeyFrame(1.0f, 0.0f, easeOut);
    rotAnim.Duration(std::chrono::milliseconds(180));
    visual.StartAnimation(L"RotationAngleInDegrees", rotAnim);
}

void MotionHelper::PlayCounterPillPop(winrt::Microsoft::UI::Xaml::FrameworkElement const& badge) {
    if (!badge || !AreAnimationsEnabled()) {
        return;
    }
    UpdateCenterPoint(badge);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;

    auto visual = ElementCompositionPreview::GetElementVisual(badge);
    auto compositor = visual.Compositor();
    auto ease = compositor.CreateCubicBezierEasingFunction({ 0.22f, 1.0f }, { 0.36f, 1.0f });

    auto scaleAnim = compositor.CreateVector3KeyFrameAnimation();
    scaleAnim.InsertKeyFrame(0.0f, { 0.88f, 0.88f, 1.0f });
    scaleAnim.InsertKeyFrame(1.0f, { 1.0f, 1.0f, 1.0f }, ease);
    scaleAnim.Duration(std::chrono::milliseconds(150));
    visual.StartAnimation(L"Scale", scaleAnim);

    auto fadeAnim = compositor.CreateScalarKeyFrameAnimation();
    fadeAnim.InsertKeyFrame(0.0f, 0.0f);
    fadeAnim.InsertKeyFrame(1.0f, 1.0f, ease);
    fadeAnim.Duration(std::chrono::milliseconds(150));
    visual.StartAnimation(L"Opacity", fadeAnim);
}

void MotionHelper::PlayLogoUnlockCelebration(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& logo,
    winrt::Microsoft::UI::Xaml::Controls::Canvas const& burstCanvas,
    winrt::Windows::UI::Color accentColor
) {
    if (!logo || !AreAnimationsEnabled()) {
        return;
    }
    UpdateCenterPoint(logo);

    using namespace winrt::Microsoft::UI::Composition;
    using namespace winrt::Microsoft::UI::Xaml::Controls;
    using namespace winrt::Microsoft::UI::Xaml::Hosting;
    using namespace winrt::Microsoft::UI::Xaml::Media;

    // 1. Celebratory 360° smooth logo spin + scale pulse around exact (16, 16, 0) center.
    auto logoVisual = ElementCompositionPreview::GetElementVisual(logo);
    auto compositor = logoVisual.Compositor();
    auto easeOut = compositor.CreateCubicBezierEasingFunction({ 0.16f, 1.0f }, { 0.30f, 1.0f });

    auto spin = compositor.CreateScalarKeyFrameAnimation();
    spin.InsertKeyFrame(0.0f, 0.0f);
    spin.InsertKeyFrame(1.0f, 360.0f, easeOut);
    spin.Duration(std::chrono::milliseconds(520));
    logoVisual.StartAnimation(L"RotationAngleInDegrees", spin);

    auto pulse = compositor.CreateVector3KeyFrameAnimation();
    pulse.InsertKeyFrame(0.0f, { 1.0f, 1.0f, 1.0f });
    pulse.InsertKeyFrame(0.32f, { 1.24f, 1.24f, 1.0f }, easeOut);
    pulse.InsertKeyFrame(1.0f, { 1.0f, 1.0f, 1.0f }, easeOut);
    pulse.Duration(std::chrono::milliseconds(480));
    logoVisual.StartAnimation(L"Scale", pulse);

    if (!burstCanvas) {
        return;
    }

    // 2. Emit 14 GPU-animated radial sparkle particles from exact center of buster-logo.svg.
    float originX = 32.0f;
    float originY = 26.0f;
    try {
        auto toBurst = logo.TransformToVisual(burstCanvas);
        const auto pt = toBurst.TransformPoint({
            static_cast<float>(logo.ActualWidth() * 0.5),
            static_cast<float>(logo.ActualHeight() * 0.5)
        });
        originX = pt.X;
        originY = pt.Y;
    } catch (...) {
        return;
    }

    static constexpr const wchar_t* kSparkles[] = { L"✦", L"★", L"✧", L"•" };
    const winrt::Windows::UI::Color palette[] = {
        accentColor,
        winrt::Windows::UI::Color{ 255, 0xFA, 0xCC, 0x15 },
        winrt::Windows::UI::Color{ 255, 0xF4, 0x72, 0xB6 },
        winrt::Windows::UI::Color{ 255, 0xC0, 0x84, 0xFC },
        winrt::Windows::UI::Color{ 255, 0x38, 0xBD, 0xF8 },
    };

    constexpr int kParticleCount = 14;
    std::vector<winrt::Microsoft::UI::Xaml::UIElement> spawned;
    spawned.reserve(kParticleCount);

    auto batch = compositor.CreateScopedBatch(CompositionBatchTypes::Animation);
    for (int i = 0; i < kParticleCount; ++i) {
        TextBlock glyph;
        glyph.Text(kSparkles[i % 4]);
        glyph.FontSize((i % 3 == 0) ? 13.0 : 10.5);
        glyph.IsHitTestVisible(false);
        glyph.Foreground(SolidColorBrush(palette[i % 5]));
        Canvas::SetLeft(glyph, 0.0);
        Canvas::SetTop(glyph, 0.0);
        burstCanvas.Children().Append(glyph);
        spawned.push_back(glyph);

        ElementCompositionPreview::SetIsTranslationEnabled(glyph, true);
        auto v = ElementCompositionPreview::GetElementVisual(glyph);
        v.CenterPoint({ 6.0f, 6.0f, 0.0f });

        const double angle = (2.0 * kPi * static_cast<double>(i)) / static_cast<double>(kParticleCount) +
            ((i % 2 == 0) ? 0.08 : -0.06);
        const double radius = 38.0 + static_cast<double>((i * 19) % 38);
        const float startX = originX - 6.0f;
        const float startY = originY - 7.0f;
        const float endX = startX + static_cast<float>(std::cos(angle) * radius);
        const float endY = startY + static_cast<float>(std::sin(angle) * radius) + 6.0f;
        const int durationMs = 460 + ((i * 37) % 180);

        auto moveAnim = compositor.CreateVector3KeyFrameAnimation();
        moveAnim.InsertKeyFrame(0.0f, { startX, startY, 0.0f });
        moveAnim.InsertKeyFrame(1.0f, { endX, endY, 0.0f }, easeOut);
        moveAnim.Duration(std::chrono::milliseconds(durationMs));
        v.StartAnimation(L"Translation", moveAnim);

        auto fadeAnim = compositor.CreateScalarKeyFrameAnimation();
        fadeAnim.InsertKeyFrame(0.0f, 1.0f);
        fadeAnim.InsertKeyFrame(0.65f, 0.95f);
        fadeAnim.InsertKeyFrame(1.0f, 0.0f, easeOut);
        fadeAnim.Duration(std::chrono::milliseconds(durationMs));
        v.StartAnimation(L"Opacity", fadeAnim);

        auto scaleAnim = compositor.CreateVector3KeyFrameAnimation();
        scaleAnim.InsertKeyFrame(0.0f, { 0.45f, 0.45f, 1.0f });
        scaleAnim.InsertKeyFrame(0.30f, { 1.15f, 1.15f, 1.0f }, easeOut);
        scaleAnim.InsertKeyFrame(1.0f, { 0.35f, 0.35f, 1.0f }, easeOut);
        scaleAnim.Duration(std::chrono::milliseconds(durationMs));
        v.StartAnimation(L"Scale", scaleAnim);
    }

    auto weakCanvas = winrt::make_weak(burstCanvas);
    batch.Completed([weakCanvas, spawned = std::move(spawned)](auto const&, auto const&) {
        if (auto canvas = weakCanvas.get()) {
            auto children = canvas.Children();
            for (const auto& el : spawned) {
                uint32_t idx = 0;
                if (children.IndexOf(el, idx)) {
                    children.RemoveAt(idx);
                }
            }
        }
    });
    batch.End();
}

void MotionHelper::ClearTracking() {
    PulsingElements().clear();
    SpinningElements().clear();
    TransitionGenerations().clear();
}

} // namespace BusterVPN
