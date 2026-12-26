#include "StartupLog.h"

#include <windows.h>
#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace BusterVPN {

namespace {

std::mutex g_logMutex;

std::filesystem::path GetLogPath() {
    wchar_t overrideDir[32768]{};
    const DWORD size = GetEnvironmentVariableW(L"BUSTERVPN_DATA_DIR", overrideDir, 32768);
    if (size && size < 32768 && std::filesystem::path(overrideDir).is_absolute()) {
        std::filesystem::create_directories(overrideDir);
        return std::filesystem::path(overrideDir) / L"winui_startup.log";
    }
    PWSTR localAppData = nullptr;
    std::filesystem::path baseDir;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData);
    if (SUCCEEDED(hr) && localAppData != nullptr) {
        baseDir = std::filesystem::path(localAppData);
        CoTaskMemFree(localAppData);
    } else {
        if (localAppData != nullptr) {
            CoTaskMemFree(localAppData);
        }
        wchar_t envBuf[MAX_PATH]{};
        const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", envBuf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            baseDir = std::filesystem::path(envBuf);
        } else {
            std::error_code ec;
            baseDir = std::filesystem::temp_directory_path(ec);
            if (ec || baseDir.empty()) {
                baseDir = std::filesystem::path(L".");
            }
        }
    }

    const auto dir = baseDir / L"BusterVPN";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir / L"winui_startup.log";
}

std::string CurrentTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto timeT = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    std::tm tmLocal{};
    localtime_s(&tmLocal, &timeT);
    char buf[32]{};
    std::snprintf(
        buf,
        sizeof(buf),
        "%04d-%02d-%02d %02d:%02d:%02d.%03lld",
        tmLocal.tm_year + 1900,
        tmLocal.tm_mon + 1,
        tmLocal.tm_mday,
        tmLocal.tm_hour,
        tmLocal.tm_min,
        tmLocal.tm_sec,
        static_cast<long long>(ms.count())
    );
    return std::string(buf);
}

void WriteLine(const std::string& line, bool truncate) {
    try {
        std::lock_guard<std::mutex> lock(g_logMutex);
        const auto path = GetLogPath();
        const std::ios_base::openmode mode = truncate ? std::ios::trunc : std::ios::app;
        std::ofstream ofs(path, mode | std::ios::binary);
        if (!ofs.is_open()) {
            return;
        }
        ofs << line << "\r\n";
        ofs.flush();
    } catch (...) {
        // Logging from catch blocks / UnhandledException must never throw or call std::terminate.
    }
}

} // namespace

void StartupLog::Reset() {
    const DWORD pid = GetCurrentProcessId();
    WriteLine("[" + CurrentTimestamp() + "] [INFO] StartupLog::Reset (pid=" + std::to_string(pid) + ")", true);
}

void StartupLog::Info(const std::string& step) {
    WriteLine("[" + CurrentTimestamp() + "] [INFO] " + step, false);
}

void StartupLog::Error(const std::string& step, int32_t hresult, const std::string& message) {
    char hrBuf[24]{};
    std::snprintf(hrBuf, sizeof(hrBuf), "0x%08X", static_cast<uint32_t>(hresult));
    WriteLine(
        "[" + CurrentTimestamp() + "] [ERROR] " + step + " | hr=" + hrBuf + " | " + message,
        false
    );
}

} // namespace BusterVPN
