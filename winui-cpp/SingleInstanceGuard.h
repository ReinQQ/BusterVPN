#pragma once

#include <windows.h>

#include <functional>
#include <mutex>

namespace BusterVPN {

class SingleInstanceGuard final {
public:
    static constexpr wchar_t kMutexName[] = L"Local\\BusterVPN.WinUI.SingleInstance";
    static constexpr wchar_t kActivateEventName[] = L"Local\\BusterVPN.WinUI.Activate";

    SingleInstanceGuard() = default;
    ~SingleInstanceGuard();

    SingleInstanceGuard(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;

    // Must run before StartupLog, WinRT initialization, and MainWindow creation.
    bool TryAcquirePrimary(const wchar_t* cmdLine = nullptr);

    // Starts waiting on the auto-reset activation event off the UI thread.
    bool StartActivationListener(std::function<void()> onActivate);

    // Blocks until any in-flight callback exits. Never call from inside onActivate.
    void StopActivationListener();

    // Must be called on the thread that acquired the mutex.
    void Release();

    [[nodiscard]] bool IsPrimary() const noexcept { return ownsMutex_; }
    [[nodiscard]] bool IsListening() const noexcept { return waitHandle_ != nullptr; }

    static bool HasMinimizedFlag(const wchar_t* cmdLine);

private:
    HANDLE mutex_{ nullptr };
    HANDLE activateEvent_{ nullptr };
    HANDLE waitHandle_{ nullptr };
    bool ownsMutex_{ false };
    DWORD ownerThreadId_{ 0 };

    std::mutex callbackMutex_;
    std::function<void()> onActivate_;

    static void SignalExistingInstance();
    static VOID CALLBACK OnActivateWaitCallback(PVOID context, BOOLEAN timerOrWaitFired);
};

} // namespace BusterVPN
