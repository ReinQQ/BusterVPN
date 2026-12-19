#pragma once

#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Windows.System.h>

namespace BusterVPN {

enum class BackdropKind {
    Mica,
    Acrylic,
    Solid,
};

class BackdropHelper {
public:
    BackdropHelper() = default;
    ~BackdropHelper();

    BackdropHelper(const BackdropHelper&) = delete;
    BackdropHelper& operator=(const BackdropHelper&) = delete;

    BackdropKind Attach(
        winrt::Microsoft::UI::Xaml::Window const& window,
        bool isLightTheme
    );

    void SetTheme(bool isLightTheme);
    void SetInputActive(bool active);
    void Detach();

    [[nodiscard]] BackdropKind Kind() const noexcept { return kind_; }

private:
    void EnsureDispatcherQueueController();

    winrt::Windows::System::DispatcherQueueController dispatcherQueueController_{ nullptr };
    winrt::Microsoft::UI::Composition::SystemBackdrops::SystemBackdropConfiguration config_{ nullptr };
    winrt::Microsoft::UI::Composition::SystemBackdrops::MicaController micaController_{ nullptr };
    winrt::Microsoft::UI::Composition::SystemBackdrops::DesktopAcrylicController acrylicController_{ nullptr };
    BackdropKind kind_{ BackdropKind::Solid };
    bool attached_{ false };
};

} // namespace BusterVPN
