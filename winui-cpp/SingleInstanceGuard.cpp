#include "SingleInstanceGuard.h"

#include <shellapi.h>

namespace BusterVPN {

SingleInstanceGuard::~SingleInstanceGuard() {
    Release();
}

bool SingleInstanceGuard::HasMinimizedFlag(const wchar_t* cmdLine) {
    if (cmdLine == nullptr || cmdLine[0] == L'\0') {
        return false;
    }

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cmdLine, &argc);
    if (argv == nullptr) {
        return false;
    }

    bool minimized = false;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--minimized") == 0 ||
            _wcsicmp(argv[i], L"-minimized") == 0 ||
            _wcsicmp(argv[i], L"/minimized") == 0) {
            minimized = true;
            break;
        }
    }

    LocalFree(argv);
    return minimized;
}

void SingleInstanceGuard::SignalExistingInstance() {
    AllowSetForegroundWindow(ASFW_ANY);

    // Retry briefly on ERROR_FILE_NOT_FOUND in case the primary just acquired the mutex
    // and has not finished creating the activation event yet.
    HANDLE ev = nullptr;
    for (int attempt = 0; attempt < 20; ++attempt) {
        ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, kActivateEventName);
        if (ev != nullptr) {
            break;
        }
        if (GetLastError() != ERROR_FILE_NOT_FOUND) {
            return;
        }
        Sleep(10);
    }

    if (ev != nullptr) {
        SetEvent(ev);
        CloseHandle(ev);
    }
}

bool SingleInstanceGuard::TryAcquirePrimary(const wchar_t* cmdLine) {
    Release();

    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (mutex == nullptr) {
        if (GetLastError() == ERROR_ACCESS_DENIED) {
            if (!HasMinimizedFlag(cmdLine)) {
                SignalExistingInstance();
            }
            return false;
        }
        return true;
    }

    const DWORD waitRes = WaitForSingleObject(mutex, 0);
    if (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_ABANDONED) {
        mutex_ = mutex;
        ownsMutex_ = true;
        ownerThreadId_ = GetCurrentThreadId();
        activateEvent_ = CreateEventW(nullptr, FALSE, FALSE, kActivateEventName);
        return true;
    }

    CloseHandle(mutex);
    if (waitRes == WAIT_TIMEOUT) {
        if (!HasMinimizedFlag(cmdLine)) {
            SignalExistingInstance();
        }
        return false;
    }

    return true;
}

bool SingleInstanceGuard::StartActivationListener(std::function<void()> onActivate) {
    StopActivationListener();
    if (!ownsMutex_ || activateEvent_ == nullptr || !onActivate) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        onActivate_ = std::move(onActivate);
    }

    if (!RegisterWaitForSingleObject(
            &waitHandle_,
            activateEvent_,
            &SingleInstanceGuard::OnActivateWaitCallback,
            this,
            INFINITE,
            WT_EXECUTEDEFAULT)) {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        onActivate_ = nullptr;
        waitHandle_ = nullptr;
        return false;
    }

    return true;
}

void SingleInstanceGuard::StopActivationListener() {
    if (waitHandle_ != nullptr) {
        HANDLE wh = waitHandle_;
        waitHandle_ = nullptr;
        UnregisterWaitEx(wh, INVALID_HANDLE_VALUE);
    }

    std::lock_guard<std::mutex> lock(callbackMutex_);
    onActivate_ = nullptr;
}

void SingleInstanceGuard::Release() {
    StopActivationListener();

    if (activateEvent_ != nullptr) {
        CloseHandle(activateEvent_);
        activateEvent_ = nullptr;
    }

    if (mutex_ != nullptr) {
        // ReleaseMutex must run on the acquiring thread.
        if (ownsMutex_ && GetCurrentThreadId() == ownerThreadId_) {
            ReleaseMutex(mutex_);
        }
        ownsMutex_ = false;
        ownerThreadId_ = 0;
        CloseHandle(mutex_);
        mutex_ = nullptr;
    }
}

VOID CALLBACK SingleInstanceGuard::OnActivateWaitCallback(PVOID context, BOOLEAN timerOrWaitFired) {
    if (timerOrWaitFired != FALSE || context == nullptr) {
        return;
    }

    auto* self = static_cast<SingleInstanceGuard*>(context);
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lock(self->callbackMutex_);
        cb = self->onActivate_;
    }
    if (cb) {
        cb();
    }
}

} // namespace BusterVPN
