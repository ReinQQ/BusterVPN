#include "pch.h"
#include "BackdropHelper.h"

namespace BusterVPN {

BackdropHelper::~BackdropHelper() {
    Detach();
}

void BackdropHelper::EnsureDispatcherQueueController() {
    if (winrt::Windows::System::DispatcherQueue::GetForCurrentThread() != nullptr) {
        return;
    }
    if (dispatcherQueueController_ != nullptr) {
        return;
    }

    DispatcherQueueOptions options{};
    options.dwSize = sizeof(DispatcherQueueOptions);
    options.threadType = DQTYPE_THREAD_CURRENT;
    options.apartmentType = DQTAT_COM_NONE;

    ABI::Windows::System::IDispatcherQueueController* rawController = nullptr;
    const HRESULT hr = CreateDispatcherQueueController(options, &rawController);
    if (SUCCEEDED(hr) && rawController != nullptr) {
        winrt::attach_abi(dispatcherQueueController_, rawController);
    }
}

BackdropKind BackdropHelper::Attach(
    winrt::Microsoft::UI::Xaml::Window const& window,
    bool isLightTheme
) {
    Detach();
    if (!window) {
        kind_ = BackdropKind::Solid;
        return kind_;
    }

    EnsureDispatcherQueueController();

    using namespace winrt::Microsoft::UI::Composition::SystemBackdrops;
    config_ = SystemBackdropConfiguration();
    config_.IsInputActive(true);
    config_.Theme(isLightTheme ? SystemBackdropTheme::Light : SystemBackdropTheme::Dark);

    auto target = window.try_as<winrt::Microsoft::UI::Composition::ICompositionSupportsSystemBackdrop>();
    if (!target) {
        kind_ = BackdropKind::Solid;
        return kind_;
    }

    try {
        if (MicaController::IsSupported()) {
            micaController_ = MicaController();
            if (micaController_.AddSystemBackdropTarget(target)) {
                micaController_.SetSystemBackdropConfiguration(config_);
                kind_ = BackdropKind::Mica;
                attached_ = true;
                return kind_;
            }
            micaController_.Close();
            micaController_ = nullptr;
        }
    } catch (...) {
        micaController_ = nullptr;
    }

    try {
        if (DesktopAcrylicController::IsSupported()) {
            acrylicController_ = DesktopAcrylicController();
            if (acrylicController_.AddSystemBackdropTarget(target)) {
                acrylicController_.SetSystemBackdropConfiguration(config_);
                kind_ = BackdropKind::Acrylic;
                attached_ = true;
                return kind_;
            }
            acrylicController_.Close();
            acrylicController_ = nullptr;
        }
    } catch (...) {
        acrylicController_ = nullptr;
    }

    kind_ = BackdropKind::Solid;
    attached_ = true;
    return kind_;
}

void BackdropHelper::SetTheme(bool isLightTheme) {
    if (config_) {
        using winrt::Microsoft::UI::Composition::SystemBackdrops::SystemBackdropTheme;
        config_.Theme(isLightTheme ? SystemBackdropTheme::Light : SystemBackdropTheme::Dark);
    }
}

void BackdropHelper::SetInputActive(bool active) {
    if (config_) {
        config_.IsInputActive(active);
    }
}

void BackdropHelper::Detach() {
    if (micaController_) {
        try {
            micaController_.Close();
        } catch (...) {
        }
        micaController_ = nullptr;
    }
    if (acrylicController_) {
        try {
            acrylicController_.Close();
        } catch (...) {
        }
        acrylicController_ = nullptr;
    }
    config_ = nullptr;
    attached_ = false;
    kind_ = BackdropKind::Solid;
}

} // namespace BusterVPN
