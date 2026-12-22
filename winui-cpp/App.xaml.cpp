#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "SingleInstanceGuard.h"
#include "StartupLog.h"

#include <atomic>
#include <exception>

using namespace winrt;
using namespace Microsoft::UI::Xaml;

namespace {
std::atomic<::BusterVPN::SingleInstanceGuard*> g_singleInstanceGuard{ nullptr };
}

namespace winrt::BusterVPN::implementation {

void App::SetSingleInstanceGuard(::BusterVPN::SingleInstanceGuard* guard) noexcept {
    g_singleInstanceGuard.store(guard, std::memory_order_release);
}

::BusterVPN::SingleInstanceGuard* App::GetSingleInstanceGuard() noexcept {
    return g_singleInstanceGuard.load(std::memory_order_acquire);
}

App::App() {
    ::BusterVPN::StartupLog::Info("App::ctor start");
    UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& args) {
        ::BusterVPN::StartupLog::Error(
            "App::UnhandledException",
            static_cast<int32_t>(args.Exception().value),
            winrt::to_string(args.Message())
        );
    });
    try {
        InitializeComponent();
        ::BusterVPN::StartupLog::Info("App::InitializeComponent ok");
    } catch (winrt::hresult_error const& ex) {
        ::BusterVPN::StartupLog::Error(
            "App::InitializeComponent",
            ex.code().value,
            winrt::to_string(ex.message())
        );
        throw;
    } catch (std::exception const& ex) {
        ::BusterVPN::StartupLog::Error("App::InitializeComponent", E_FAIL, ex.what());
        throw;
    }
}

void App::OnLaunched(LaunchActivatedEventArgs const&) {
    ::BusterVPN::StartupLog::Info("App::OnLaunched creating MainWindow");
    try {
        auto main = make_self<MainWindow>();
        window_ = main.as<Microsoft::UI::Xaml::Window>();
        if (::BusterVPN::SingleInstanceGuard::HasMinimizedFlag(GetCommandLineW()) && main->StartInTray()) {
            ::BusterVPN::StartupLog::Info("App::OnLaunched minimized to tray");
            return;
        }
        window_.Activate();
        ::BusterVPN::StartupLog::Info("App::OnLaunched window Activated ok");
    } catch (winrt::hresult_error const& ex) {
        ::BusterVPN::StartupLog::Error(
            "App::OnLaunched",
            ex.code().value,
            winrt::to_string(ex.message())
        );
        throw;
    } catch (std::exception const& ex) {
        ::BusterVPN::StartupLog::Error("App::OnLaunched", E_FAIL, ex.what());
        throw;
    }
}

} // namespace winrt::BusterVPN::implementation

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    ::BusterVPN::SingleInstanceGuard singleInstanceGuard;
    if (!singleInstanceGuard.TryAcquirePrimary(GetCommandLineW())) {
        return 0;
    }

    struct GuardPtrReset {
        explicit GuardPtrReset(::BusterVPN::SingleInstanceGuard* guard) noexcept {
            ::winrt::BusterVPN::implementation::App::SetSingleInstanceGuard(guard);
        }
        ~GuardPtrReset() {
            ::winrt::BusterVPN::implementation::App::SetSingleInstanceGuard(nullptr);
        }
    } guardPtrReset(&singleInstanceGuard);

    ::BusterVPN::StartupLog::Reset();
    try {
        ::BusterVPN::StartupLog::Info("wWinMain::init_apartment");
        winrt::init_apartment(winrt::apartment_type::single_threaded);

        ::BusterVPN::StartupLog::Info("wWinMain::Application::Start");
        ::winrt::Microsoft::UI::Xaml::Application::Start([](auto&&) {
            ::winrt::make<::winrt::BusterVPN::implementation::App>();
        });
        ::BusterVPN::StartupLog::Info("wWinMain::Application::Start exited cleanly");
        return 0;
    } catch (winrt::hresult_error const& ex) {
        ::BusterVPN::StartupLog::Error(
            "wWinMain",
            ex.code().value,
            winrt::to_string(ex.message())
        );
        return ex.code().value;
    } catch (std::exception const& ex) {
        ::BusterVPN::StartupLog::Error("wWinMain", E_FAIL, ex.what());
        return 1;
    } catch (...) {
        ::BusterVPN::StartupLog::Error("wWinMain", E_UNEXPECTED, "Unknown unhandled C++ exception");
        return 1;
    }
}
