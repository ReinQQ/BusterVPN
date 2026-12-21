#pragma once

#include "App.xaml.g.h"

namespace BusterVPN {
class SingleInstanceGuard;
}

namespace winrt::BusterVPN::implementation {

struct App : AppT<App> {
    App();
    void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&);

    static void SetSingleInstanceGuard(::BusterVPN::SingleInstanceGuard* guard) noexcept;
    static ::BusterVPN::SingleInstanceGuard* GetSingleInstanceGuard() noexcept;

private:
    winrt::Microsoft::UI::Xaml::Window window_{ nullptr };
};

} // namespace winrt::BusterVPN::implementation
