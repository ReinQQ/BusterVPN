#include "pch.h"
#include "MainWindow.xaml.h"
#include "App.xaml.h"
#include "AppIconHelper.h"
#include "FfiBridge.h"
#include "MotionHelper.h"
#include "SingleInstanceGuard.h"
#include "StartupLog.h"
#include "WindowPositioner.h"

#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

#include <winrt/Windows.System.Threading.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <commdlg.h>
#include <array>
#include <cmath>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winsvc.h>
#include <fstream>
#include <ctime>
#include <stdexcept>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Input;
using namespace Microsoft::UI::Xaml::Media;
using namespace Microsoft::UI::Xaml::Media::Imaging;
using namespace Windows::Data::Json;
using namespace Windows::System;

namespace winrt::BusterVPN::implementation {

namespace {

constexpr int kWindowWidth = ::BusterVPN::WindowPositioner::kDefaultWindowWidthDip;
constexpr int kWindowHeight = ::BusterVPN::WindowPositioner::kDefaultWindowHeightDip;

bool WriteClipboardUtf8(HWND hwnd, const std::string& utf8) {
    const std::wstring wide = ::BusterVPN::Utf8ToWide(utf8);
    if (!OpenClipboard(hwnd)) {
        if (!OpenClipboard(nullptr)) {
            return false;
        }
    }
    EmptyClipboard();
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem == nullptr) {
        CloseClipboard();
        return false;
    }
    void* ptr = GlobalLock(hMem);
    if (ptr == nullptr) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    std::memcpy(ptr, wide.c_str(), bytes);
    GlobalUnlock(hMem);
    if (SetClipboardData(CF_UNICODETEXT, hMem) == nullptr) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

ScrollViewer FindDescendantScrollViewer(DependencyObject const& root) {
    if (!root) {
        return nullptr;
    }
    if (auto sv = root.try_as<ScrollViewer>()) {
        return sv;
    }
    const int count = VisualTreeHelper::GetChildrenCount(root);
    for (int i = 0; i < count; ++i) {
        if (auto found = FindDescendantScrollViewer(VisualTreeHelper::GetChild(root, i))) {
            return found;
        }
    }
    return nullptr;
}

std::string ToUtf8(winrt::hstring const& h) {
    return ::BusterVPN::WideToUtf8(std::wstring_view(h));
}

winrt::hstring ToHString(std::string const& s) {
    return winrt::hstring(::BusterVPN::Utf8ToWide(s));
}

bool EqualsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (tolower(static_cast<unsigned char>(a[i])) != tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string TrimLowerAscii(std::string s) {
    while (!s.empty() && isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    for (auto& c : s) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool ContainsAccessDeniedHint(const std::string& err) {
    const std::string lower = TrimLowerAscii(err);
    return lower.find("access is denied") != std::string::npos ||
           lower.find("0x80070005") != std::string::npos ||
           lower.find("failed to open") != std::string::npos ||
           lower.find("administrative") != std::string::npos ||
           err.find("Отказано в доступе") != std::string::npos ||
           err.find("отказано в доступе") != std::string::npos;
}

std::string MaskIpAddress(const std::string& ip) {
    if (ip.empty()) return "•••.•••.•••.•••";
    const auto firstDot = ip.find('.');
    if (firstDot != std::string::npos) {
        const auto secondDot = ip.find('.', firstDot + 1);
        if (secondDot != std::string::npos) {
            return ip.substr(0, secondDot) + ".•••.•••";
        }
    }
    return "••••:••••:••••";
}

Brush ThemeBrush(const wchar_t* key) {
    auto resources = Application::Current().Resources();
    auto boxKey = box_value(winrt::hstring(key));
    if (resources.HasKey(boxKey)) {
        return resources.Lookup(boxKey).try_as<Brush>();
    }
    return nullptr;
}

Style ThemeStyle(const wchar_t* key) {
    auto resources = Application::Current().Resources();
    auto boxKey = box_value(winrt::hstring(key));
    if (resources.HasKey(boxKey)) {
        return resources.Lookup(boxKey).try_as<Style>();
    }
    return nullptr;
}

std::wstring ToLowerWideAscii(const std::string& utf8) {
    return ::BusterVPN::Utf8ToWide(TrimLowerAscii(utf8));
}

// Strips leading Regional Indicator flag emoji pairs (U+1F1E6..U+1F1FF, e.g. 🇩🇪 -> rendered as tiny "DE")
// and redundant leading ISO country-code prefixes (e.g. "[DE] ", "DE - ", "DE ") since the rounded flag is shown beside it.
std::string CleanProfileDisplayName(const std::string& rawName, const std::string& countryCode) {
    size_t pos = 0;
    auto skipSpacesAndPunct = [&](size_t& p) {
        while (p < rawName.size()) {
            const unsigned char ch = static_cast<unsigned char>(rawName[p]);
            if (ch == ' ' || ch == '\t' || ch == '-' || ch == '|' || ch == ':') {
                ++p;
            } else if (p + 2 < rawName.size() &&
                       static_cast<unsigned char>(rawName[p]) == 0xE2 &&
                       static_cast<unsigned char>(rawName[p + 1]) == 0x80 &&
                       (static_cast<unsigned char>(rawName[p + 2]) == 0x93 ||
                        static_cast<unsigned char>(rawName[p + 2]) == 0x94)) {
                p += 3;
            } else {
                break;
            }
        }
    };

    while (pos < rawName.size() && std::isspace(static_cast<unsigned char>(rawName[pos]))) {
        ++pos;
    }

    // Strip leading UTF-8 Regional Indicator symbols (4-byte sequences: F0 9F 87 A6..BF)
    bool strippedFlag = false;
    while (pos + 3 < rawName.size() &&
           static_cast<unsigned char>(rawName[pos]) == 0xF0 &&
           static_cast<unsigned char>(rawName[pos + 1]) == 0x9F &&
           static_cast<unsigned char>(rawName[pos + 2]) == 0x87 &&
           static_cast<unsigned char>(rawName[pos + 3]) >= 0xA6 &&
           static_cast<unsigned char>(rawName[pos + 3]) <= 0xBF) {
        pos += 4;
        strippedFlag = true;
    }
    if (strippedFlag) {
        skipSpacesAndPunct(pos);
    }

    if (countryCode.size() == 2) {
        const char c0 = static_cast<char>(std::tolower(static_cast<unsigned char>(countryCode[0])));
        const char c1 = static_cast<char>(std::tolower(static_cast<unsigned char>(countryCode[1])));
        // Match "[DE] "
        if (pos + 4 <= rawName.size() &&
            rawName[pos] == '[' &&
            std::tolower(static_cast<unsigned char>(rawName[pos + 1])) == c0 &&
            std::tolower(static_cast<unsigned char>(rawName[pos + 2])) == c1 &&
            rawName[pos + 3] == ']') {
            pos += 4;
            skipSpacesAndPunct(pos);
        } else if (pos + 3 <= rawName.size() &&
                   std::tolower(static_cast<unsigned char>(rawName[pos])) == c0 &&
                   std::tolower(static_cast<unsigned char>(rawName[pos + 1])) == c1 &&
                   (rawName[pos + 2] == ' ' || rawName[pos + 2] == '-' || rawName[pos + 2] == '|' || rawName[pos + 2] == ':')) {
            pos += 2;
            skipSpacesAndPunct(pos);
        }
    }

    std::string cleaned = (pos < rawName.size()) ? rawName.substr(pos) : rawName;
    return cleaned.empty() ? rawName : cleaned;
}

std::string ResolveCoresDirectory() {
    wchar_t exePath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::filesystem::path dir = std::filesystem::path(exePath).parent_path();
        std::error_code ec;
        if (std::filesystem::is_directory(dir / L"cores", ec)) {
            return ::BusterVPN::WideToUtf8((dir / L"cores").wstring());
        }
        auto walker = dir;
        for (int i = 0; i < 4; ++i) {
            if (!walker.has_parent_path()) break;
            walker = walker.parent_path();
            if (std::filesystem::is_directory(walker / L"cores", ec)) {
                return ::BusterVPN::WideToUtf8((walker / L"cores").wstring());
            }
        }
    }
    wchar_t localAppData[MAX_PATH]{};
    const DWORD laLen = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (laLen > 0 && laLen < MAX_PATH) {
        return ::BusterVPN::WideToUtf8((std::filesystem::path(localAppData) / L"BusterVPN" / L"cores").wstring());
    }
    return "cores";
}

std::wstring ResolveBusterCtlExe() {
    wchar_t exePath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::filesystem::path dir = std::filesystem::path(exePath).parent_path();
        std::error_code ec;
        if (std::filesystem::is_regular_file(dir / L"busterctl.exe", ec)) {
            return (dir / L"busterctl.exe").wstring();
        }
        auto walker = dir;
        for (int i = 0; i < 5; ++i) {
            if (!walker.has_parent_path()) break;
            walker = walker.parent_path();
            const auto targetBin = walker / L"target" / L"release" / L"busterctl.exe";
            if (std::filesystem::is_regular_file(targetBin, ec)) {
                return targetBin.wstring();
            }
        }
    }
    std::error_code ec;
    const std::filesystem::path progBin(L"C:\\Program Files\\BusterVPN\\busterctl.exe");
    if (std::filesystem::is_regular_file(progBin, ec)) {
        return progBin.wstring();
    }
    return {};
}

std::string ReadClipboardUtf8() {
    if (!OpenClipboard(nullptr)) {
        return {};
    }
    std::string out;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data != nullptr) {
        const auto* wstr = static_cast<const wchar_t*>(GlobalLock(data));
        if (wstr != nullptr) {
            out = ::BusterVPN::WideToUtf8(std::wstring_view(wstr));
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return out;
}

constexpr std::array<const char*, 5> DnsNames{ "Default", "Cloudflare", "Quad9", "AdGuard", "Custom" };

double Counter(JsonObject const& obj, const wchar_t* name, double fallback = 0) {
    if (!obj.HasKey(name) || obj.Lookup(name).ValueType() != JsonValueType::Number) return fallback;
    const auto value = obj.GetNamedNumber(name);
    return std::isfinite(value) && value >= 0 ? value : fallback;
}

std::wstring FormatTraffic(double bytes, bool en, bool speed = false) {
    const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB", L"PB", L"EB" };
    const wchar_t* ru[] = { L"Б", L"КБ", L"МБ", L"ГБ", L"ТБ", L"ПБ", L"ЭБ" };
    size_t i = 0;
    while (bytes >= 1024 && i < 6) {
        bytes /= 1024;
        ++i;
    }
    wchar_t text[64]{};
    swprintf_s(text, L"%.*f %ls%ls", i && bytes < 100 ? 1 : 0, bytes,
        en ? units[i] : ru[i], speed ? (en ? L"/s" : L"/с") : L"");
    return text;
}

std::string FormatProcMemText(const ::BusterVPN::ProcessMemoryInfo& info, bool compact) {
    if (!info.running) {
        return compact ? "0M" : "—";
    }
    if (info.accessDenied && info.mb <= 0.01) {
        return "N/A";
    }
    char buf[32]{};
    if (compact) {
        std::snprintf(buf, sizeof(buf), "%.0fM", info.mb);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f MB", info.mb);
    }
    return std::string(buf);
}

std::string GenerateUuidV4() {
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) {
        return "00000000-0000-4000-8000-000000000001";
    }
    char buf[40]{};
    std::snprintf(
        buf,
        sizeof(buf),
        "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        static_cast<unsigned long>(guid.Data1),
        static_cast<unsigned int>(guid.Data2),
        static_cast<unsigned int>(guid.Data3),
        static_cast<unsigned int>(guid.Data4[0]),
        static_cast<unsigned int>(guid.Data4[1]),
        static_cast<unsigned int>(guid.Data4[2]),
        static_cast<unsigned int>(guid.Data4[3]),
        static_cast<unsigned int>(guid.Data4[4]),
        static_cast<unsigned int>(guid.Data4[5]),
        static_cast<unsigned int>(guid.Data4[6]),
        static_cast<unsigned int>(guid.Data4[7])
    );
    return std::string(buf);
}

std::string CurrentUtcIso8601() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[32]{};
    std::snprintf(
        buf,
        sizeof(buf),
        "%04u-%02u-%02uT%02u:%02u:%02uZ",
        static_cast<unsigned int>(st.wYear),
        static_cast<unsigned int>(st.wMonth),
        static_cast<unsigned int>(st.wDay),
        static_cast<unsigned int>(st.wHour),
        static_cast<unsigned int>(st.wMinute),
        static_cast<unsigned int>(st.wSecond)
    );
    return std::string(buf);
}

std::string NormalizeExeName(std::string raw) {
    while (!raw.empty() && (isspace(static_cast<unsigned char>(raw.front())) || raw.front() == '"' || raw.front() == '\'')) {
        raw.erase(raw.begin());
    }
    while (!raw.empty() && (isspace(static_cast<unsigned char>(raw.back())) || raw.back() == '"' || raw.back() == '\'')) {
        raw.pop_back();
    }
    const auto sep = raw.find_last_of("\\/");
    if (sep != std::string::npos) {
        raw = raw.substr(sep + 1);
    }
    for (auto& c : raw) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    if (raw.empty()) {
        return {};
    }
    if (raw.size() < 4 || raw.compare(raw.size() - 4, 4, ".exe") != 0) {
        raw += ".exe";
    }
    return raw;
}

std::string DetectRuleMatchType(const std::string& value) {
    if (value.find('/') != std::string::npos || value.find(':') != std::string::npos) {
        return "ipCidr";
    }
    bool allIpChars = !value.empty();
    int dots = 0;
    for (char ch : value) {
        if (ch == '.') {
            ++dots;
        } else if (!isdigit(static_cast<unsigned char>(ch))) {
            allIpChars = false;
            break;
        }
    }
    if (allIpChars && dots == 3) {
        return "ipCidr";
    }
    if (value.find('.') != std::string::npos) {
        return "domainSuffix";
    }
    return "domainKeyword";
}

std::string SafeJsonString(JsonObject const& obj, const wchar_t* key, const std::string& fallback = "") {
    if (obj.HasKey(key) && obj.Lookup(key).ValueType() == JsonValueType::String) {
        return ToUtf8(obj.GetNamedString(key, L""));
    }
    return fallback;
}

std::vector<std::string> ReadExecutableList(JsonObject const& obj, const wchar_t* key) {
    std::vector<std::string> out;
    if (obj.HasKey(key) && obj.Lookup(key).ValueType() == JsonValueType::Array) {
        const auto arr = obj.GetNamedArray(key);
        out.reserve(arr.Size());
        for (uint32_t i = 0; i < arr.Size(); ++i) {
            if (arr.GetAt(i).ValueType() == JsonValueType::String) {
                const std::string item = NormalizeExeName(ToUtf8(arr.GetStringAt(i)));
                if (!item.empty() && std::find(out.begin(), out.end(), item) == out.end()) {
                    out.push_back(item);
                }
            }
        }
    }
    return out;
}

JsonArray VectorToJsonArray(const std::vector<std::string>& items) {
    JsonArray arr;
    for (const auto& item : items) {
        arr.Append(JsonValue::CreateStringValue(ToHString(item)));
    }
    return arr;
}

struct SplitAppPreset {
    const char* exeName;
    const wchar_t* label;
};

constexpr SplitAppPreset kSplitAppPresets[] = {
    { "chrome.exe", L"Chrome" },
    { "firefox.exe", L"Firefox" },
    { "discord.exe", L"Discord" },
    { "steam.exe", L"Steam" },
    { "telegram.exe", L"Telegram" },
    { "spotify.exe", L"Spotify" },
    { "epicgameslauncher.exe", L"Epic Games" },
    { "code.exe", L"VS Code" },
};

std::unordered_map<std::wstring, BitmapImage>& FlagBitmapCache() {
    static std::unordered_map<std::wstring, BitmapImage> cache;
    return cache;
}

BitmapImage ResolveCachedFlagBitmap(const std::wstring& fullPath, int decodeW = 48, int decodeH = 32) {
    if (fullPath.empty()) {
        return nullptr;
    }
    auto& cache = FlagBitmapCache();
    if (const auto it = cache.find(fullPath); it != cache.end()) {
        return it->second;
    }
    BitmapImage bmp;
    bmp.DecodePixelWidth(decodeW);
    bmp.DecodePixelHeight(decodeH);
    bmp.UriSource(Windows::Foundation::Uri(winrt::hstring(fullPath)));
    cache.emplace(fullPath, bmp);
    return bmp;
}

std::filesystem::path ResolveCurrentAppDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) throw std::runtime_error("GetModuleFileNameW failed");
    path.resize(length);
    const auto dir = std::filesystem::path(path).parent_path();
    if (!dir.is_absolute()) throw std::runtime_error("Invalid application path");
    return dir;
}

std::filesystem::path LocalUpdateData() {
    PWSTR local = nullptr;
    check_hresult(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> guard(local, CoTaskMemFree);
    return std::filesystem::path(local);
}

void LogUpdateError(const std::string& message) noexcept {
    try {
        const auto dir = LocalUpdateData() / L"BusterVPN" / L"logs";
        std::filesystem::create_directories(dir);
        JsonObject entry;
        entry.Insert(L"stage", JsonValue::CreateStringValue(L"winui"));
        entry.Insert(L"timestamp", JsonValue::CreateNumberValue(static_cast<double>(std::time(nullptr))));
        entry.Insert(L"message", JsonValue::CreateStringValue(ToHString(message)));
        std::ofstream(dir / L"updater.log", std::ios::app | std::ios::binary) << ToUtf8(entry.Stringify()) << '\n';
    } catch (...) {
        ::BusterVPN::StartupLog::Info("Unable to append updater.log");
    }
}

bool IsDirectoryWritable(const std::filesystem::path& dir) {
    const auto probe = dir / (L".buster_upd_probe_" + std::to_wstring(GetCurrentProcessId()));
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

struct ServiceHandle {
    SC_HANDLE value;
    ~ServiceHandle() { if (value) CloseServiceHandle(value); }
};

bool ServiceRequiresElevation() {
    ServiceHandle scm{ OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT) };
    if (!scm.value) return true;
    ServiceHandle svc{ OpenServiceW(scm.value, L"BusterVPNService",
        SERVICE_QUERY_STATUS | SERVICE_STOP | SERVICE_START) };
    return !svc.value && GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST;
}

bool ServiceAbsentOrStopped() {
    ServiceHandle scm{ OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT) };
    if (!scm.value) return false;
    ServiceHandle svc{ OpenServiceW(scm.value, L"BusterVPNService", SERVICE_QUERY_STATUS) };
    if (!svc.value) return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST;
    SERVICE_STATUS status{};
    return QueryServiceStatus(svc.value, &status) && status.dwCurrentState == SERVICE_STOPPED;
}

JsonObject RequireServiceResult(const ::BusterVPN::PipeResult& response) {
    JsonObject env;
    if (!response.ok() || !JsonObject::TryParse(ToHString(response.responseLine), env) ||
        (env.HasKey(L"error") && env.Lookup(L"error").ValueType() != JsonValueType::Null) ||
        !env.HasKey(L"result") || env.Lookup(L"result").ValueType() != JsonValueType::Object) {
        throw std::runtime_error(response.errorMessage.empty() ? "VPN service request failed" : response.errorMessage);
    }
    return env.GetNamedObject(L"result");
}

bool CoreServiceIdle() {
    ::BusterVPN::PipeClient client;
    const auto response = client.GetStatus();
    if (!response.ok()) return ServiceAbsentOrStopped();
    const auto state = RequireServiceResult(response);
    return EqualsIgnoreCase(ToUtf8(state.GetNamedString(L"status")), "disconnected") &&
           !state.GetNamedBoolean(L"kill_switch", false);
}

void DisconnectBeforeUpdate(bool active, bool en) {
    try {
        ::BusterVPN::PipeClient client;
        auto reply = client.GetStatus();
        if (!reply.ok() && !active && ServiceAbsentOrStopped()) {
            if (::BusterVPN::FfiBridge::DisableWinInetProxy() != 0) throw std::runtime_error("WinINET rollback failed");
            return;
        }
        const auto state = RequireServiceResult(reply);
        const auto status = ToUtf8(state.GetNamedString(L"status"));
        if (EqualsIgnoreCase(status, "disconnecting")) throw std::runtime_error("VPN busy");
        if (active || !EqualsIgnoreCase(status, "disconnected") || state.GetNamedBoolean(L"kill_switch", false)) {
            const auto result = RequireServiceResult(client.DisconnectTunnel());
            if (!result.GetNamedBoolean(L"success", false)) throw std::runtime_error("Disconnect rejected");
        }
        if (::BusterVPN::FfiBridge::DisableWinInetProxy() != 0) throw std::runtime_error("WinINET rollback failed");
    } catch (...) {
        throw std::runtime_error(en ? "Could not confirm VPN and proxy shutdown. Update stopped."
            : "Не удалось подтвердить отключение VPN и прокси. Обновление остановлено.");
    }
}

void LaunchNativeUpdate(const std::filesystem::path& runner, const std::filesystem::path& job,
                        bool hasService, bool en) {
    const bool needWrite = !IsDirectoryWritable(ResolveCurrentAppDirectory());
    const bool needService = hasService && ServiceRequiresElevation();
    const std::wstring args = L"--job \"" + job.wstring() + L"\"";
    const auto cwd = runner.parent_path();
    HANDLE process = nullptr;
    if (needWrite || needService) {
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        info.lpVerb = L"runas";
        info.lpFile = runner.c_str();
        info.lpParameters = args.c_str();
        info.lpDirectory = cwd.c_str();
        info.nShow = SW_HIDE;
        if (!ShellExecuteExW(&info)) {
            if (GetLastError() == ERROR_CANCELLED) {
                throw std::runtime_error(en ? "Elevation cancelled. The update is ready to retry."
                    : "Запрос прав отменён. Обновление готово к повторной установке.");
            }
            throw_last_error();
        }
        process = info.hProcess;
    } else {
        std::wstring cmd = L"\"" + runner.wstring() + L"\" " + args;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(runner.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW, nullptr, cwd.c_str(), &startup, &pi)) throw_last_error();
        CloseHandle(pi.hThread);
        process = pi.hProcess;
    }
    if (!process || process == INVALID_HANDLE_VALUE) throw std::runtime_error("Updater handle unavailable");
    const DWORD wait = WaitForSingleObject(process, 250);
    CloseHandle(process);
    if (wait != WAIT_TIMEOUT) throw std::runtime_error("Updater exited before handoff");
}

} // namespace

::BusterVPN::AppLang MainWindow::CurrentLang() const {
    return ::BusterVPN::Localization::ParseLang(activeLanguage_);
}

MainWindow::MainWindow() {
    ::BusterVPN::StartupLog::Info("MainWindow::ctor start");
    try {
        InitializeComponent();
        ::BusterVPN::StartupLog::Info("MainWindow::InitializeComponent ok");

        InitializeTypographyAndAssets();
        AttachCompositionMotion();
        InitializeFeatureControls();

        auto queue = DispatcherQueue();
        ponyCompanion_.Attach(PonyOverlayCanvas(), queue);

        easterEggResetTimer_ = queue.CreateTimer();
        easterEggResetTimer_.Interval(std::chrono::milliseconds(3000));
        auto weak = get_weak();
        easterEggResetTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->easterEggResetTimer_.Stop();
                self->easterEggClicks_ = 0;
                self->VersionBadgeText().Text(::BusterVPN::AppVersionBadge);
                self->VersionBadgeBorder().BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
                self->VersionBadgeText().Foreground(ThemeBrush(L"BusterTextSecondaryBrush"));
            }
        });

        toastHideTimer_ = queue.CreateTimer();
        toastHideTimer_.Interval(std::chrono::milliseconds(2500));
        toastHideTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->toastHideTimer_.Stop();
                ::BusterVPN::MotionHelper::HideToastAnimated(self->SecretToastBanner());
            }
        });

        quickAnswerHideTimer_ = queue.CreateTimer();
        quickAnswerHideTimer_.Interval(std::chrono::milliseconds(3000));
        quickAnswerHideTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->quickAnswerHideTimer_.Stop();
                const std::string q = TrimLowerAscii(ToUtf8(self->SearchBox().Text()));
                if (q != "ip" && q != "status") {
                    self->QuickAnswerCard().Visibility(Visibility::Collapsed);
                }
            }
        });

        resizeDebounceTimer_ = queue.CreateTimer();
        resizeDebounceTimer_.Interval(std::chrono::milliseconds(45));
        resizeDebounceTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->resizeDebounceTimer_.Stop();
                const bool iconic = (self->hwnd_ != nullptr && IsIconic(self->hwnd_) != FALSE);
                if (!self->isResizing_ && !self->windowMinimized_ && !self->windowHidden_ && !iconic) {
                    self->UpdateTitleBarChrome();
                    self->SyncAllSlidingPills(true);
                    if (self->PonyOverlayCanvas()) {
                        self->ponyCompanion_.UpdateBounds(
                            self->PonyOverlayCanvas().ActualWidth(),
                            self->PonyOverlayCanvas().ActualHeight()
                        );
                    }
                }
            }
        });

        sessionTimer_ = queue.CreateTimer();
        sessionTimer_.Interval(std::chrono::seconds(1));
        sessionTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->UpdateSessionTimerDisplay();
            }
        });

        ipRefreshTimer_ = queue.CreateTimer();
        ipRefreshTimer_.IsRepeating(false);
        ipRefreshTimer_.Interval(std::chrono::milliseconds(1200));
        ipRefreshTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                const bool retry = self->ipAutoRetryPending_;
                self->ipAutoRetryPending_ = false;
                self->RefreshExternalIpAsync(retry);
            }
        });

        startupUpdateTimer_ = queue.CreateTimer();
        startupUpdateTimer_.IsRepeating(false);
        startupUpdateTimer_.Interval(std::chrono::seconds(5));
        startupUpdateTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                if (!self->updateInstallInFlight_.load() && self->preparedRunnerPath_.empty()) {
                    try {
                        std::error_code ec;
                        const auto work = LocalUpdateData() / L"Temp" / L"BusterVPN_Update";
                        if (!GetEnvironmentVariableW(L"BUSTERVPN_DATA_DIR", nullptr, 0)) {
                            std::filesystem::remove(work / L"buster-updater-runner.exe", ec);
                        }
                    } catch (...) {
                        LogUpdateError("Deferred runner cleanup failed");
                    }
                    self->StartUpdateCheckAsync(true);
                }
            }
        });
        startupUpdateTimer_.Start();

        auto appWin = AppWindow();
        hwnd_ = ::BusterVPN::WindowPositioner::GetWindowHandle(*this);
        ::BusterVPN::WindowPositioner::ConfigureCompactChrome(*this, appWin);
        ::BusterVPN::WindowPositioner::InstallMinSizeSubclass(
            hwnd_,
            ::BusterVPN::WindowPositioner::kMinWindowWidthDip,
            ::BusterVPN::WindowPositioner::kMinWindowHeightDip,
            [weak, queue]() {
                queue.TryEnqueue([weak]() {
                    if (auto self = weak.get()) {
                        self->ScheduleResizeLayoutUpdate();
                    }
                });
            },
            [weak, queue](bool resizing) {
                queue.TryEnqueue([weak, resizing]() {
                    if (auto self = weak.get()) {
                        self->isResizing_ = resizing;
                        self->ponyCompanion_.SetResizing(resizing);
                        if (resizing) {
                            if (self->resizeDebounceTimer_) {
                                self->resizeDebounceTimer_.Stop();
                            }
                        } else if (!self->windowMinimized_ && !self->windowHidden_) {
                            self->UpdateTitleBarChrome();
                            self->SyncAllSlidingPills(true);
                            if (self->PonyOverlayCanvas()) {
                                self->ponyCompanion_.UpdateBounds(
                                    self->PonyOverlayCanvas().ActualWidth(),
                                    self->PonyOverlayCanvas().ActualHeight()
                                );
                            }
                        }
                    }
                });
            },
            [weak, queue](bool minimized) {
                queue.TryEnqueue([weak, minimized]() {
                    if (auto self = weak.get()) {
                        const bool iconic = (self->hwnd_ != nullptr && IsIconic(self->hwnd_) != FALSE);
                        if (minimized && !iconic) {
                            self->SetWindowMinimizedState(false);
                            return;
                        }
                        if (!minimized && iconic) {
                            self->SetWindowMinimizedState(true);
                            return;
                        }
                        self->SetWindowMinimizedState(minimized);
                    }
                });
            }
        );

        const std::wstring icoPath = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(L"icons\\buster.ico");
        if (appWin && !icoPath.empty()) {
            appWin.SetIcon(winrt::hstring(icoPath));
        }
        ::BusterVPN::WindowPositioner::PositionPopoverSafely(hwnd_, appWin, kWindowWidth, kWindowHeight);

        RootGrid().Loaded([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->UpdateTitleBarChrome();
                const auto& theme = ::BusterVPN::ThemeManager::FindTheme(self->activeThemeId_);
                self->SyncAllToggleSwitches(theme);
                self->SyncAllSlidingPills(true);
            }
        });
        RootGrid().SizeChanged([weak](auto const&, SizeChangedEventArgs const& args) {
            if (auto self = weak.get()) {
                const bool iconic = (self->hwnd_ != nullptr && IsIconic(self->hwnd_) != FALSE);
                if (self->windowMinimized_ || self->windowHidden_ || iconic) {
                    return;
                }
                const auto sz = args.NewSize();
                if (sz.Width < 100.0f || sz.Height < 100.0f) {
                    return;
                }
                self->ScheduleResizeLayoutUpdate();
            }
        });
        PonyOverlayCanvas().SizeChanged([weak](auto const&, SizeChangedEventArgs const& args) {
            if (auto self = weak.get()) {
                const bool iconic = (self->hwnd_ != nullptr && IsIconic(self->hwnd_) != FALSE);
                if (self->windowMinimized_ || self->windowHidden_ || iconic) {
                    return;
                }
                const auto sz = args.NewSize();
                if (sz.Width < 100.0f || sz.Height < 100.0f) {
                    return;
                }
                self->ponyCompanion_.UpdateBounds(static_cast<double>(sz.Width), static_cast<double>(sz.Height));
            }
        });
        NavButtonsGrid().SizeChanged([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->UpdateTabButtonStyles(true);
            }
        });
        PresetsButtonsGrid().SizeChanged([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->UpdatePresetButtonStyles(true);
            }
        });
        LangButtonsGrid().SizeChanged([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->UpdateLanguageButtons(true);
            }
        });
        LogsListView().Loaded([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->EnsureLogsInnerScrollViewer();
            }
        });

        ApplyLanguage(activeLanguage_);
        ApplyActiveTheme();
        RebuildThemesGrid();
        SetActiveTab(ActiveTab::Main);
        UpdateTitleBarChrome();

        Activated([weak](auto const&, WindowActivatedEventArgs const& args) {
            if (auto self = weak.get()) {
                const bool active = (args.WindowActivationState() != WindowActivationState::Deactivated);
                self->backdropHelper_.SetInputActive(active);
                if (active && !self->windowHidden_ && (self->hwnd_ == nullptr || IsIconic(self->hwnd_) == FALSE)) {
                    if (self->windowMinimized_) {
                        self->SetWindowMinimizedState(false);
                    } else {
                        self->ponyCompanion_.SetPaused(false);
                        if (self->PonyOverlayCanvas()) {
                            self->ponyCompanion_.UpdateBounds(
                                self->PonyOverlayCanvas().ActualWidth(),
                                self->PonyOverlayCanvas().ActualHeight()
                            );
                        }
                    }
                }
            }
        });

        ::BusterVPN::TrayCallbacks trayCallbacks;
        trayCallbacks.onOpenSearch = [weak, queue]() {
            queue.TryEnqueue([weak]() {
                if (auto self = weak.get()) {
                    self->RestoreAndFocusWindow();
                }
            });
        };
        trayCallbacks.onToggleConnect = [weak, queue]() {
            queue.TryEnqueue([weak]() {
                if (auto self = weak.get()) {
                    if (EqualsIgnoreCase(self->currentStatus_, "connected") || !self->IsTunnelBusy()) {
                        self->OnConnectClicked(nullptr, nullptr);
                    }
                }
            });
        };
        trayCallbacks.onSmartConnect = [weak, queue]() {
            queue.TryEnqueue([weak]() {
                if (auto self = weak.get()) {
                    self->OnSmartConnectClicked(nullptr, nullptr);
                }
            });
        };
        trayCallbacks.onQuit = [weak, queue]() {
            queue.TryEnqueue([weak]() {
                if (auto self = weak.get()) {
                    self->PerformExplicitQuit();
                }
            });
        };
        trayAndHotkey_.SetLanguage(CurrentLang() == ::BusterVPN::AppLang::En);
        trayAndHotkey_.Initialize(std::move(trayCallbacks));

        if (auto* guard = App::GetSingleInstanceGuard()) {
            guard->StartActivationListener([weak, queue]() {
                queue.TryEnqueue([weak]() {
                    if (auto self = weak.get()) {
                        self->RestoreAndFocusWindow();
                    }
                });
            });
        }

        if (appWin) {
            appWin.Changed([weak](
                winrt::Microsoft::UI::Windowing::AppWindow const& sender,
                winrt::Microsoft::UI::Windowing::AppWindowChangedEventArgs const& args
            ) {
                if (auto self = weak.get()) {
                    if (args.DidPresenterChange() || args.DidSizeChange()) {
                        bool minimized = (self->hwnd_ != nullptr && IsIconic(self->hwnd_) != FALSE);
                        if (!minimized) {
                            if (auto presenter = sender.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()) {
                                minimized = (presenter.State() == winrt::Microsoft::UI::Windowing::OverlappedPresenterState::Minimized);
                            }
                        }
                        self->SetWindowMinimizedState(minimized);
                    }
                    if ((args.DidSizeChange() || args.DidPresenterChange()) &&
                        !self->windowMinimized_ && !self->windowHidden_) {
                        self->ScheduleResizeLayoutUpdate();
                    }
                }
            });
            appWin.Closing([this](auto const&, auto const& args) {
                if (!explicitQuitRequested_) {
                    args.Cancel(true);
                    HideToTray();
                }
            });
        }

        statusTimer_ = queue.CreateTimer();
        statusTimer_.Interval(std::chrono::milliseconds(1500));
        statusTimer_.Tick([weak](auto const&, auto const&) {
            if (auto self = weak.get()) {
                if (self->windowHidden_ || self->windowMinimized_ || self->isResizing_) {
                    return;
                }
                self->PollServiceStatus();
                if (!self->ponyCompanion_.IsDragging()) {
                    self->RefreshLogsAndMetrics();
                }
            }
        });
        statusTimer_.Start();

        Closed([this](auto const&, auto const&) {
            explicitQuitRequested_ = true;
            if (subscriptionTimer_) subscriptionTimer_.Stop();
            if (statusTimer_) statusTimer_.Stop();
            if (easterEggResetTimer_) easterEggResetTimer_.Stop();
            if (toastHideTimer_) toastHideTimer_.Stop();
            if (quickAnswerHideTimer_) quickAnswerHideTimer_.Stop();
            if (resizeDebounceTimer_) resizeDebounceTimer_.Stop();
            if (sessionTimer_) sessionTimer_.Stop();
            if (ipRefreshTimer_) ipRefreshTimer_.Stop();
            if (startupUpdateTimer_) startupUpdateTimer_.Stop();
            StopRepeatingAnimations();
            ::BusterVPN::MotionHelper::ClearTracking();
            ::BusterVPN::AppIconHelper::ClearCache();
            FlagBitmapCache().clear();
            ponyCompanion_.Detach();
            backdropHelper_.Detach();
            if (auto* guard = App::GetSingleInstanceGuard()) {
                guard->StopActivationListener();
            }
            trayAndHotkey_.Shutdown();
            ::BusterVPN::WindowPositioner::RemoveMinSizeSubclass(hwnd_);
        });

        LoadProfilesAndSettings();
        LoadCapabilities();
        PollServiceStatus();
        LoadSubscriptionsAsync();
        SearchBox().Focus(FocusState::Programmatic);
        ::BusterVPN::StartupLog::Info("MainWindow::ctor complete");
    } catch (winrt::hresult_error const& ex) {
        ::BusterVPN::StartupLog::Error("MainWindow::ctor", ex.code().value, ToUtf8(ex.message()));
        throw;
    } catch (std::exception const& ex) {
        ::BusterVPN::StartupLog::Error("MainWindow::ctor", E_FAIL, ex.what());
        throw;
    }
}

MainWindow::~MainWindow() {
    if (subscriptionTimer_) subscriptionTimer_.Stop();
    if (statusTimer_) statusTimer_.Stop();
    if (easterEggResetTimer_) easterEggResetTimer_.Stop();
    if (toastHideTimer_) toastHideTimer_.Stop();
    if (quickAnswerHideTimer_) quickAnswerHideTimer_.Stop();
    if (resizeDebounceTimer_) resizeDebounceTimer_.Stop();
    if (sessionTimer_) sessionTimer_.Stop();
    if (ipRefreshTimer_) ipRefreshTimer_.Stop();
    if (startupUpdateTimer_) startupUpdateTimer_.Stop();
    ::BusterVPN::MotionHelper::ClearTracking();
    ::BusterVPN::AppIconHelper::ClearCache();
    FlagBitmapCache().clear();
    ponyCompanion_.Detach();
    backdropHelper_.Detach();
    if (auto* guard = App::GetSingleInstanceGuard()) {
        guard->StopActivationListener();
    }
    trayAndHotkey_.Shutdown();
    ::BusterVPN::WindowPositioner::RemoveMinSizeSubclass(hwnd_);
}

void MainWindow::InitializeTypographyAndAssets() {
    displayBoldFont_ = ::BusterVPN::ThemeManager::ResolveLocalFont(
        L"Unbounded-Bold.ttf",
        L"Unbounded",
        L""
    );
    displayFont_ = ::BusterVPN::ThemeManager::ResolveLocalFont(
        L"Unbounded-SemiBold.ttf",
        L"Unbounded",
        L""
    );
    bodyMediumFont_ = ::BusterVPN::ThemeManager::ResolveLocalFont(
        L"Unbounded-Medium.ttf",
        L"Unbounded",
        L""
    );
    bodyFont_ = ::BusterVPN::ThemeManager::ResolveLocalFont(
        L"Unbounded-Regular.ttf",
        L"Unbounded",
        L""
    );
    bodyLightFont_ = ::BusterVPN::ThemeManager::ResolveLocalFont(
        L"Unbounded-Light.ttf",
        L"Unbounded",
        L""
    );
    bodySemiBoldFont_ = displayFont_;
    monoFont_ = ::BusterVPN::ThemeManager::ResolveLocalFont(
        L"JetBrainsMono-Regular.ttf",
        L"JetBrains Mono",
        L""
    );

    BrandTitleText().FontFamily(displayBoldFont_);
    HeroStateTitleText().FontFamily(displayBoldFont_);
    HeroStateSubtitleText().FontFamily(bodyLightFont_);
    SessionTimerText().FontFamily(bodyMediumFont_);
    HeroServerPingText().FontFamily(bodyMediumFont_);
    VersionBadgeText().FontFamily(bodyMediumFont_);
    SearchBox().FontFamily(bodyFont_);
    ServersSearchBox().FontFamily(bodyFont_);
    StatusText().FontFamily(bodyMediumFont_);
    QuickAnswerText().FontFamily(bodyFont_);
    ExternalIpValueText().FontFamily(bodyMediumFont_);
    ExternalIpMetaText().FontFamily(bodyLightFont_);
    RamReadoutText().FontFamily(bodyLightFont_);
    DetailedRamText().FontFamily(bodyLightFont_);
    SectionAppearanceTitle().FontFamily(displayFont_);
    SectionServiceTitle().FontFamily(displayFont_);
    SectionUpdatesTitle().FontFamily(displayFont_);
    SectionDiagnosticsTitle().FontFamily(displayFont_);
    SectionSplitTunnelTitle().FontFamily(displayFont_);
    SectionNetworkDnsTitle().FontFamily(displayFont_);
    SectionCustomRulesTitle().FontFamily(displayFont_);
    ImportModalTitle().FontFamily(displayFont_);
    ProcessPickerTitle().FontFamily(displayFont_);

    // Keep user's vector SVG logo rasterized crisply at 2x+ DPI via ms-appx:///assets/icons/buster-logo.svg.
    if (auto svg = BrandIconSvgSource()) {
        svg.RasterizePixelWidth(64.0);
        svg.RasterizePixelHeight(64.0);
    }
}

void MainWindow::AttachCompositionMotion() {
    // Keep exact centered pivots for rotation/scale GPU animations.
    ::BusterVPN::MotionHelper::BindCenteredPivot(BrandIconImage());
    ::BusterVPN::MotionHelper::BindCenteredPivot(VersionBadgeBorder());
    ::BusterVPN::MotionHelper::BindCenteredPivot(IpRefreshIcon());
    ::BusterVPN::MotionHelper::BindCenteredPivot(ExternalIpEyeIcon());
    ::BusterVPN::MotionHelper::BindCenteredPivot(HeroOrbitRing());

    // Initialize Composition-animated Hero overlay opacities to 0 synchronously (keep XAML Opacity=1
    // so WinUI 3 never culls Composition Visual.Opacity animations).
    ::BusterVPN::MotionHelper::SetOpacitySmooth(HeroConnectedCore(), 0.0f, 0);
    ::BusterVPN::MotionHelper::SetOpacitySmooth(HeroHoverFill(), 0.0f, 0);
    ::BusterVPN::MotionHelper::SetOpacitySmooth(HeroHoverRim(), 0.0f, 0);
    ::BusterVPN::MotionHelper::SetOpacitySmooth(HeroOrbitRing(), 0.0f, 0);

    // Minimalist Hero Connect hover border/tint + 1.0 -> 1.04 icon scale + crisp 0.96 press-in.
    auto weak = get_weak();
    ::BusterVPN::MotionHelper::AttachHeroButtonInteractions(
        ConnectButton(),
        HeroPowerIcon(),
        HeroHoverFill(),
        HeroHoverRim(),
        [weak]() -> bool {
            if (auto self = weak.get()) {
                return !EqualsIgnoreCase(self->currentStatus_, "connected") &&
                       !EqualsIgnoreCase(self->currentStatus_, "connecting") &&
                       !EqualsIgnoreCase(self->currentStatus_, "disconnecting");
            }
            return false;
        }
    );

    // Restrained Fluent tactile press-in on compact icon buttons (zero hover text scaling).
    ::BusterVPN::MotionHelper::AttachTactilePress(QuitHeaderButton(), 0.985f);
    ::BusterVPN::MotionHelper::AttachTactilePress(ExternalIpEyeButton(), 0.985f);
    ::BusterVPN::MotionHelper::AttachTactilePress(ExternalIpRefreshButton(), 0.985f);
    ::BusterVPN::MotionHelper::AttachTactilePress(LogsClearButton(), 0.985f);
}

Border MainWindow::CreateRoundedFlag(
    const std::string& countryCode,
    double width,
    double height,
    double cornerRadius
) {
    Border flagBorder;
    flagBorder.Width(width);
    flagBorder.Height(height);
    flagBorder.CornerRadius(CornerRadiusHelper::FromUniformRadius(cornerRadius));
    flagBorder.BorderThickness(ThicknessHelper::FromUniformLength(1.0));
    flagBorder.BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
    flagBorder.UseLayoutRounding(true);
    flagBorder.VerticalAlignment(VerticalAlignment::Center);

    std::wstring iconPath;
    if (!countryCode.empty()) {
        iconPath = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(
            L"flags\\" + ToLowerWideAscii(countryCode) + L".png"
        );
    }
    if (iconPath.empty()) {
        iconPath = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(L"icons\\icon.png");
    }
    if (auto bmp = ResolveCachedFlagBitmap(iconPath, 48, 32)) {
        ImageBrush imgBrush;
        imgBrush.ImageSource(bmp);
        imgBrush.Stretch(Stretch::UniformToFill);
        flagBorder.Background(imgBrush);
    } else {
        flagBorder.Background(ThemeBrush(L"BusterCardAltBrush"));
    }
    return flagBorder;
}

Border MainWindow::CreateServerIconElement(
    const std::string& countryCode,
    const std::string& fallbackLabel,
    double width,
    double height,
    double cornerRadius
) {
    // 1. Valid ISO-3166 country flag PNG (assets/flags/<iso2>.png)
    if (!countryCode.empty()) {
        const std::wstring flagPath = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(
            L"flags\\" + ToLowerWideAscii(countryCode) + L".png"
        );
        if (!flagPath.empty()) {
            return CreateRoundedFlag(countryCode, width, height, cornerRadius);
        }
    }

    // 2. Matching local brand/service SVG (e.g., VK, Cloudflare, Yandex, Hetzner, Oracle, AWS)
    if (const auto brand = ::BusterVPN::AppIconHelper::ResolveServiceIcon(fallbackLabel); brand.has_value()) {
        const bool isLight = ::BusterVPN::ThemeManager::FindTheme(activeThemeId_).isLight;
        const double svgSize = std::clamp(height + 2.0, 16.0, 20.0);
        Border host;
        host.Width(width);
        host.Height(height);
        host.UseLayoutRounding(true);
        host.VerticalAlignment(VerticalAlignment::Center);
        host.HorizontalAlignment(HorizontalAlignment::Center);
        host.Child(::BusterVPN::AppIconHelper::CreateIconElement(*brand, isLight, svgSize, false));
        return host;
    }

    // 3. Fallback BusterVPN icon
    return CreateRoundedFlag("", width, height, cornerRadius);
}

void MainWindow::ScheduleResizeLayoutUpdate() {
    const bool iconic = (hwnd_ != nullptr && IsIconic(hwnd_) != FALSE);
    if (isResizing_ || windowMinimized_ || windowHidden_ || iconic) {
        return;
    }
    if (resizeDebounceTimer_) {
        resizeDebounceTimer_.Stop();
        resizeDebounceTimer_.Start();
    } else {
        UpdateTitleBarChrome();
        if (PonyOverlayCanvas()) {
            ponyCompanion_.UpdateBounds(
                PonyOverlayCanvas().ActualWidth(),
                PonyOverlayCanvas().ActualHeight()
            );
        }
    }
}

void MainWindow::ShowTransientQuickAnswer(const std::wstring& message, int durationMs) {
    if (!QuickAnswerCard() || !QuickAnswerText()) {
        return;
    }
    QuickAnswerText().Text(winrt::hstring(message));
    QuickAnswerCard().Visibility(Visibility::Visible);
    if (quickAnswerHideTimer_) {
        quickAnswerHideTimer_.Stop();
        quickAnswerHideTimer_.Interval(std::chrono::milliseconds(durationMs));
        quickAnswerHideTimer_.Start();
    }
}

void MainWindow::ShowPersistentQuickAnswer(const std::wstring& message) {
    if (!QuickAnswerCard() || !QuickAnswerText()) {
        return;
    }
    if (quickAnswerHideTimer_) {
        quickAnswerHideTimer_.Stop();
    }
    QuickAnswerText().Text(winrt::hstring(message));
    QuickAnswerCard().Visibility(Visibility::Visible);
}

void MainWindow::UpdateTitleBarChrome() {
    auto appWin = AppWindow();
    const HWND hwnd = ::BusterVPN::WindowPositioner::GetWindowHandle(*this);
    ::BusterVPN::WindowPositioner::UpdateTitleBarLayout(
        hwnd,
        appWin,
        TitleBarHeaderGrid(),
        BrandEasterEggHost(),
        HeaderActionsPanel(),
        CaptionInsetSpacer()
    );
    if (auto svg = BrandIconSvgSource()) {
        double scale = 1.0;
        if (RootGrid() && RootGrid().XamlRoot()) {
            scale = std::max(1.0, RootGrid().XamlRoot().RasterizationScale());
        }
        const double targetPx = std::max(64.0, std::ceil(32.0 * scale * 2.0));
        if (std::abs(svg.RasterizePixelWidth() - targetPx) > 1.0) {
            svg.RasterizePixelWidth(targetPx);
            svg.RasterizePixelHeight(targetPx);
        }
    }
}

void MainWindow::SyncAllToggleSwitches(const ::BusterVPN::ThemeDefinition& theme) {
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(AdBlockToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(AutoSubsToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(TunToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(ProxyToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(KillSwitchToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(SplitTunnelEnabledToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(BypassLanToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(BypassRuToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(BlockQuicToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(MlpSecretToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(MlpCompanionToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(AutoConnectBootToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(AutostartWindowsToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(MinimizeToTrayToggle(), theme);
    ::BusterVPN::ThemeManager::SyncToggleSwitchVisuals(LogsAutoScrollToggle(), theme);
}

void MainWindow::ApplyLanguage(const std::string& langCode) {
    activeLanguage_ = EqualsIgnoreCase(langCode, "en") ? "en" : "ru";
    const auto lang = CurrentLang();
    const auto& s = ::BusterVPN::Localization::Strings(lang);

    trayAndHotkey_.SetLanguage(lang == ::BusterVPN::AppLang::En);

    // Header & navigation
    HeaderAddText().Text(s.addHeaderBtn);
    ToolTipService::SetToolTip(HeaderAddButton(), box_value(s.addHeaderTooltip));
    ToolTipService::SetToolTip(QuitHeaderButton(), box_value(s.quitTooltip));
    TabMainLabel().Text(s.tabMain);
    TabServersLabel().Text(s.tabServers);
    TabRoutingLabel().Text(s.tabRouting);
    TabSettingsLabel().Text(s.tabSettings);

    // Main tab
    SearchBox().PlaceholderText(s.searchPlaceholder);
    ServersSearchBox().PlaceholderText(
        lang == ::BusterVPN::AppLang::En
            ? L"Search by country, city, brand (spain, greece, vk, de)..."
            : L"Поиск по стране, городу, бренду (испания, греция, vk, de)..."
    );
    ToolTipService::SetToolTip(SmartConnectButton(), box_value(s.smartConnectTooltip));
    PresetExceptRuButton().Content(box_value(s.presetExceptRu));
    PresetAllTrafficButton().Content(box_value(s.presetAllTraffic));
    PresetSelectedButton().Content(box_value(s.presetSelected));
    TunToggleLabel().Text(s.tunLabel);
    ProxyToggleLabel().Text(s.proxyLabel);
    KillSwitchToggleLabel().Text(s.killSwitchLabel);
    TunSubtitleText().Text(s.tunSubtitle);
    ProxySubtitleText().Text(s.proxySubtitle);
    KillSwitchSubtitleText().Text(s.killSwitchSubtitle);
    NetworkLockHintText().Text(s.lockHint);
    KillSwitchSplitHintText().Text(s.killSwitchSplitWarn);
    EmptyMainAddButton().Content(box_value(s.addServerOrSubBtn));

    // External IP bar
    ExternalIpCaption().Text(s.externalIpTitle);
    ExternalSplitBadgeText().Text(s.externalSplitBadge);
    ToolTipService::SetToolTip(ExternalIpRefreshButton(), box_value(s.externalIpRefreshTooltip));
    RenderExternalIpBar();

    // Servers tab
    ServersAddButton().Content(box_value(s.addServerOrSubBtn));
    PingAllButton().Content(box_value(s.pingAllBtn));
    RefreshAllSubsButton().Content(box_value(s.refreshAllSubsBtn));
    LocalizeFeatures();
    ActiveSubsHeader().Text(s.activeSubsHeader);
    EmptyServersTitle().Text(s.emptyServersTitle);
    EmptyServersSubtitle().Text(s.emptyServersSubtitle);
    EmptyServersAddButton().Content(box_value(s.addServerOrSubBtn));

    // Import modal
    ImportModalTitle().Text(s.importModalTitle);
    ImportTabLinkButton().Content(box_value(s.importTabLink));
    ImportTabSubButton().Content(box_value(s.importTabSub));
    ImportLinkHintText().Text(s.importLinkHint);
    ImportLinksInput().PlaceholderText(s.importLinkPlaceholder);
    PasteClipboardButton().Content(box_value(s.pasteClipboardBtn));
    ImportLinkSubmitButton().Content(box_value(s.importSubmitBtn));
    ImportSubHintText().Text(s.importSubHint);
    ImportSubNameInput().PlaceholderText(s.importSubNamePlaceholder);
    ImportSubSubmitButton().Content(box_value(s.importSubSubmitBtn));

    // Settings page
    SectionAppearanceTitle().Text(s.secAppearance);
    MlpSecretLabel().Text(s.mlpSecretLabel);
    MlpCompanionLabel().Text(s.mlpCompanionLabel);
    SectionServiceTitle().Text(s.secService);
    ServiceInstallButton().Content(box_value(s.svcInstallBtn));
    ServiceStartButton().Content(box_value(s.svcStartBtn));
    ServiceRestartButton().Content(box_value(s.svcRestartBtn));
    AutoConnectBootLabel().Text(s.autoConnectBootLabel);
    AutostartWinLabel().Text(s.autostartWinLabel);
    MinimizeTrayLabel().Text(s.minimizeTrayLabel);
    LanguageLabel().Text(s.languageLabel);
    SectionUpdatesTitle().Text(s.secUpdates);
    CheckUpdateButton().Content(box_value(s.checkUpdatesBtn));
    RenderUpdateUiState();
    CoresHeaderLabel().Text(s.coresHeader);
    VerifyCoresButton().Content(box_value(s.verifyCoresBtn));
    UpdateCoresButton().Content(box_value(s.updateCoresBtn));
    SectionDiagnosticsTitle().Text(s.secDiagnostics);
    DiagConflictsBtn().Content(box_value(s.checkConflictsBtn));
    DiagRestartBtn().Content(box_value(s.restartSvcDiagBtn));
    DiagFlushDnsBtn().Content(box_value(s.flushDnsBtn));
    DiagCleanKsBtn().Content(box_value(s.cleanKsBtn));
    DiagnosticsSummaryText().Text(s.diagDefaultText);
    LogsHeaderLabel().Text(s.logsHeader);
    LogsAutoScrollLabel().Text(s.logsAutoScrollLabel);
    LogsCopyButtonText().Text(s.logsCopyBtn);
    ToolTipService::SetToolTip(LogsClearButton(), box_value(s.logsClearBtn));
    LogsBottomButton().Content(box_value(s.logsBottomBtn));

    // Routing tab & process picker
    RoutingReconnectNoteText().Text(s.routingReconnectNote);
    RoutingReconnectButton().Content(box_value(s.routingReconnectBtn));
    SectionSplitTunnelTitle().Text(s.secSplitTunnel);
    SplitModeBypassButton().Content(box_value(s.splitModeBypassBtn));
    SplitModeProxyButton().Content(box_value(s.splitModeProxyBtn));
    SplitPresetsHeader().Text(s.splitPresetsHeader);
    SplitActiveAppsHeader().Text(s.splitActiveAppsHeader);
    SplitEmptyAppsText().Text(s.splitEmptyAppsText);
    PickRunningAppButton().Content(box_value(s.pickRunningAppBtn));
    BrowseExeButton().Content(box_value(s.browseExeBtn));
    ManualExeInput().PlaceholderText(s.manualExePlaceholder);
    AddManualExeButton().Content(box_value(s.addManualExeBtn));
    SectionNetworkDnsTitle().Text(s.secNetworkDns);
    BypassLanLabel().Text(s.bypassLanLabel);
    BypassRuLabel().Text(s.bypassRuLabel);
    BlockQuicLabel().Text(s.blockQuicLabel);
    SectionCustomRulesTitle().Text(s.secCustomRules);
    CustomRuleInput().PlaceholderText(s.customRulePlaceholder);
    RuleActionDirectBtn().Content(box_value(s.ruleActionDirect));
    RuleActionProxyBtn().Content(box_value(s.ruleActionProxy));
    RuleActionBlockBtn().Content(box_value(s.ruleActionBlock));
    AddCustomRuleButton().Content(box_value(s.addCustomRuleBtn));
    CustomRulesEmptyText().Text(s.customRulesEmptyText);
    ProcessPickerTitle().Text(s.processPickerTitle);
    ProcessPickerSearchInput().PlaceholderText(s.processPickerSearchPlaceholder);
    ProcessPickerRefreshButton().Content(box_value(s.processPickerRefreshBtn));

    if (!lastServiceState_.empty() && lastServiceState_ != "Unknown") {
        ServiceStatusText().Text(
            winrt::hstring(std::wstring(s.svcStatePrefix) + ::BusterVPN::Localization::ServiceStateLabel(lang, lastServiceState_))
        );
    } else {
        ServiceStatusText().Text(s.svcChecking);
    }

    UpdateLanguageButtons();
    ApplyStatusToUi(currentStatus_, activeProfileName_);
    RebuildThemesGrid();
    RenderCoresStatus();
    RenderFilteredProfiles();
    serversViewDirty_ = true;
    subscriptionsDirty_ = true;
    routingViewDirty_ = true;
    if (activeTab_ == ActiveTab::Servers) {
        RenderServersPage();
        RenderSubscriptions();
    } else if (activeTab_ == ActiveTab::Routing) {
        RenderRoutingTab();
    }
}

void MainWindow::SetActiveTab(ActiveTab tab) {
    const bool changed = (activeTab_ != tab);
    activeTab_ = tab;

    auto setPanel = [](UIElement const& panel, bool visible) {
        if (!visible) {
            ::BusterVPN::MotionHelper::ResetElementVisual(panel);
            panel.Visibility(Visibility::Collapsed);
        } else {
            panel.Visibility(Visibility::Visible);
        }
    };

    setPanel(MainTabPanel(), tab == ActiveTab::Main);
    setPanel(ServersTabPanel(), tab == ActiveTab::Servers);
    setPanel(RoutingTabPanel(), tab == ActiveTab::Routing);
    setPanel(SettingsTabPanel(), tab == ActiveTab::Settings);
    UpdateTabButtonStyles(!changed);

    if (changed && RootGrid().IsLoaded()) {
        UIElement target{ nullptr };
        if (tab == ActiveTab::Main) target = MainTabPanel();
        else if (tab == ActiveTab::Servers) target = ServersTabPanel();
        else if (tab == ActiveTab::Routing) target = RoutingTabPanel();
        else target = SettingsTabPanel();
        if (target) {
            ::BusterVPN::MotionHelper::AnimateTabEntrance(target);
        }
    }

    if (tab == ActiveTab::Main) {
        UpdatePresetButtonStyles(true);
    } else if (tab == ActiveTab::Servers) {
        if (subscriptionsDirty_) {
            RenderSubscriptions();
        }
        if (serversViewDirty_) {
            RenderServersPage();
        }
    } else if (tab == ActiveTab::Routing) {
        if (routingViewDirty_) {
            RenderRoutingTab();
        }
    } else if (tab == ActiveTab::Settings) {
        RefreshServiceAndCoresAsync();
        auto weak = get_weak();
        DispatcherQueue().TryEnqueue([weak]() {
            if (auto self = weak.get()) {
                self->UpdateLanguageButtons(true);
            }
        });
    }
}

void MainWindow::UpdateTabButtonStyles(bool instantPill) {
    auto activeFg = ThemeBrush(L"BusterAccentTextBrush");
    auto normalFg = ThemeBrush(L"BusterTextPrimaryBrush");
    auto applyFg = [&](Button const& btn, ActiveTab t) {
        btn.Foreground(activeTab_ == t ? activeFg : normalFg);
    };
    applyFg(TabMainButton(), ActiveTab::Main);
    applyFg(TabServersButton(), ActiveTab::Servers);
    applyFg(TabRoutingButton(), ActiveTab::Routing);
    applyFg(TabSettingsButton(), ActiveTab::Settings);

    Button targetBtn = TabMainButton();
    if (activeTab_ == ActiveTab::Servers) targetBtn = TabServersButton();
    else if (activeTab_ == ActiveTab::Routing) targetBtn = TabRoutingButton();
    else if (activeTab_ == ActiveTab::Settings) targetBtn = TabSettingsButton();

    ::BusterVPN::MotionHelper::MoveSlidingPill(
        NavActivePill(),
        targetBtn,
        NavButtonsGrid(),
        120.0,
        instantPill || !RootGrid().IsLoaded()
    );
}

void MainWindow::UpdatePresetButtonStyles(bool instantPill) {
    auto activeFg = ThemeBrush(L"BusterAccentTextBrush");
    auto normalFg = ThemeBrush(L"BusterTextPrimaryBrush");
    const bool isAllTraffic = EqualsIgnoreCase(activePresetId_, "all_traffic");
    const bool isSelected = EqualsIgnoreCase(activePresetId_, "selected_services");
    const bool isExceptRu = !isAllTraffic && !isSelected;

    PresetExceptRuButton().Foreground(isExceptRu ? activeFg : normalFg);
    PresetAllTrafficButton().Foreground(isAllTraffic ? activeFg : normalFg);
    PresetSelectedButton().Foreground(isSelected ? activeFg : normalFg);

    Button targetBtn = PresetExceptRuButton();
    if (isAllTraffic) targetBtn = PresetAllTrafficButton();
    else if (isSelected) targetBtn = PresetSelectedButton();

    ::BusterVPN::MotionHelper::MoveSlidingPill(
        PresetActivePill(),
        targetBtn,
        PresetsButtonsGrid(),
        150.0,
        instantPill || !RootGrid().IsLoaded()
    );
}

void MainWindow::UpdateLanguageButtons(bool instantPill) {
    const bool isRu = (CurrentLang() == ::BusterVPN::AppLang::Ru);
    auto activeFg = ThemeBrush(L"BusterAccentTextBrush");
    auto normalFg = ThemeBrush(L"BusterTextPrimaryBrush");
    LangRuButton().Foreground(isRu ? activeFg : normalFg);
    LangEnButton().Foreground(!isRu ? activeFg : normalFg);

    ::BusterVPN::MotionHelper::MoveSlidingPill(
        LangActivePill(),
        isRu ? LangRuButton() : LangEnButton(),
        LangButtonsGrid(),
        46.0,
        instantPill || !RootGrid().IsLoaded()
    );
}

void MainWindow::SyncAllSlidingPills(bool instant) {
    UpdateTabButtonStyles(instant);
    if (activeTab_ == ActiveTab::Main) {
        UpdatePresetButtonStyles(instant);
    } else if (activeTab_ == ActiveTab::Settings) {
        UpdateLanguageButtons(instant);
    }
}

void MainWindow::OnTabMainClicked(IInspectable const&, RoutedEventArgs const&) {
    SetActiveTab(ActiveTab::Main);
}

void MainWindow::OnTabServersClicked(IInspectable const&, RoutedEventArgs const&) {
    SetActiveTab(ActiveTab::Servers);
}

void MainWindow::OnTabRoutingClicked(IInspectable const&, RoutedEventArgs const&) {
    SetActiveTab(ActiveTab::Routing);
}

void MainWindow::OnTabSettingsClicked(IInspectable const&, RoutedEventArgs const&) {
    SetActiveTab(ActiveTab::Settings);
}

void MainWindow::OnDismissErrorClicked(IInspectable const&, RoutedEventArgs const&) {
    ClearError();
}

void MainWindow::RebuildThemesGrid() {
    auto grid = ThemesGrid();
    if (!grid) {
        return;
    }

    grid.Children().Clear();
    grid.ColumnDefinitions().Clear();
    grid.RowDefinitions().Clear();
    themeTiles_.clear();

    const auto visible = ::BusterVPN::ThemeManager::VisibleThemes(mlpSecretUnlocked_);
    const auto lang = CurrentLang();
    const int cols = (visible.size() >= 20) ? 5 : 4;
    const int rows = static_cast<int>((visible.size() + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));

    for (int c = 0; c < cols; ++c) {
        ColumnDefinition cd;
        cd.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        grid.ColumnDefinitions().Append(cd);
    }
    for (int r = 0; r < rows; ++r) {
        RowDefinition rd;
        rd.Height(GridLengthHelper::Auto());
        grid.RowDefinitions().Append(rd);
    }

    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    auto weak = get_weak();
    for (size_t i = 0; i < visible.size(); ++i) {
        const auto& theme = visible[i];
        const bool isSelected = (theme.id == activeThemeId_);
        const wchar_t* themeLabel = ::BusterVPN::Localization::ThemeName(lang, theme.id);

        Button tile;
        tile.Style(secondaryStyle);
        tile.Height(86.0);
        tile.HorizontalAlignment(HorizontalAlignment::Stretch);
        tile.VerticalAlignment(VerticalAlignment::Stretch);
        tile.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        tile.VerticalContentAlignment(VerticalAlignment::Stretch);
        tile.Padding(ThicknessHelper::FromLengths(10, 10, 10, 8));
        tile.CornerRadius(CornerRadiusHelper::FromUniformRadius(12));
        tile.BorderBrush(isSelected
            ? ThemeBrush(L"BusterSwatchSelectedBrush")
            : ThemeBrush(L"BusterSubtleBorderBrush"));
        tile.BorderThickness(ThicknessHelper::FromUniformLength(isSelected ? 2.0 : 1.0));
        tile.UseLayoutRounding(true);
        ToolTipService::SetToolTip(tile, box_value(winrt::hstring(themeLabel)));

        Grid content;
        content.RowSpacing(7);
        content.HorizontalAlignment(HorizontalAlignment::Stretch);
        content.VerticalAlignment(VerticalAlignment::Stretch);
        RowDefinition swatchRow;
        swatchRow.Height(GridLengthHelper::Auto());
        RowDefinition labelRow;
        labelRow.Height(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        content.RowDefinitions().Append(swatchRow);
        content.RowDefinitions().Append(labelRow);

        Border swatch;
        swatch.HorizontalAlignment(HorizontalAlignment::Stretch);
        swatch.Height(28.0);
        swatch.CornerRadius(CornerRadiusHelper::FromUniformRadius(8));
        swatch.BorderThickness(ThicknessHelper::FromUniformLength(1.0));
        swatch.BorderBrush(ThemeBrush(L"BusterSwatchBorderBrush"));
        swatch.Background(::BusterVPN::ThemeManager::CreateThemeGradient(theme));
        swatch.BackgroundSizing(BackgroundSizing::OuterBorderEdge);
        swatch.UseLayoutRounding(true);
        Grid::SetRow(swatch, 0);
        content.Children().Append(swatch);

        TextBlock label;
        label.Text(winrt::hstring(themeLabel));
        label.FontFamily(bodyFont_);
        label.FontWeight(Windows::UI::Text::FontWeights::Normal());
        label.FontSize(10.5);
        label.LineHeight(13.5);
        label.MaxLines(2);
        label.TextWrapping(TextWrapping::WrapWholeWords);
        label.TextTrimming(TextTrimming::CharacterEllipsis);
        label.TextAlignment(TextAlignment::Center);
        label.HorizontalAlignment(HorizontalAlignment::Center);
        label.VerticalAlignment(VerticalAlignment::Center);
        label.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        Grid::SetRow(label, 1);
        content.Children().Append(label);

        tile.Content(content);

        const std::string chosenId = theme.id;
        tile.Click([weak, chosenId](auto const&, auto const&) {
            if (auto self = weak.get()) {
                if (self->activeThemeId_ == chosenId) {
                    return;
                }
                self->activeThemeId_ = chosenId;
                self->ApplyActiveTheme();
                self->PersistSettingsFromUi();
            }
        });

        const int r = static_cast<int>(i / static_cast<size_t>(cols));
        const int c = static_cast<int>(i % static_cast<size_t>(cols));
        Grid::SetRow(tile, r);
        Grid::SetColumn(tile, c);
        grid.Children().Append(tile);
        ::BusterVPN::MotionHelper::AttachTactilePress(tile, 0.985f);
        themeTiles_.emplace_back(theme.id, tile);
    }

    MlpSettingsPanel().Visibility(mlpSecretUnlocked_ ? Visibility::Visible : Visibility::Collapsed);
    suppressToggleEvents_ = true;
    MlpSecretToggle().IsOn(mlpSecretUnlocked_);
    MlpCompanionToggle().IsOn(mlpPonyCompanionEnabled_);
    suppressToggleEvents_ = false;
}

void MainWindow::UpdateThemeSelectionHighlight() {
    auto selectedBrush = ThemeBrush(L"BusterSwatchSelectedBrush");
    auto normalBrush = ThemeBrush(L"BusterSubtleBorderBrush");
    for (auto const& [id, tile] : themeTiles_) {
        if (!tile) {
            continue;
        }
        const bool isSelected = (id == activeThemeId_);
        tile.BorderBrush(isSelected ? selectedBrush : normalBrush);
        tile.BorderThickness(ThicknessHelper::FromUniformLength(isSelected ? 2.0 : 1.0));
    }
}

void MainWindow::ApplyActiveTheme() {
    activeThemeId_ = ::BusterVPN::ThemeManager::ResolveActiveThemeId(activeThemeId_, mlpSecretUnlocked_);
    const auto& theme = ::BusterVPN::ThemeManager::FindTheme(activeThemeId_);

    if (backdropHelper_.Kind() == ::BusterVPN::BackdropKind::Solid) {
        backdropHelper_.Attach(*this, theme.isLight);
    } else {
        backdropHelper_.SetTheme(theme.isLight);
    }
    const bool shouldCrossfade = hasAppliedInitialTheme_ && RootGrid().IsLoaded();
    if (shouldCrossfade) {
        ::BusterVPN::ThemeManager::SnapshotAmbientForCrossfade(
            AmbientGradientLayer(),
            AmbientCrossfadeLayer()
        );
    }

    const bool solidFallback = backdropHelper_.Kind() == ::BusterVPN::BackdropKind::Solid;
    ::BusterVPN::ThemeManager::ApplyToWindow(
        RootGrid(),
        AmbientGradientLayer(),
        AmbientGlowLayer(),
        AuraStrip(),
        theme,
        solidFallback
    );
    hasAppliedInitialTheme_ = true;
    if (shouldCrossfade) {
        ::BusterVPN::MotionHelper::CrossfadeOverlay(AmbientCrossfadeLayer());
    }
    ::BusterVPN::WindowPositioner::ApplyTitleBarTheme(AppWindow(), theme.isLight, theme.textPrimary);
    SyncAllToggleSwitches(theme);
    UpdateThemeSelectionHighlight();
    UpdateHeroVisualState();
    UpdateToggleStatusDots();
    SyncAllSlidingPills(true);
    SyncPonyOverlayState();

    subscriptionsDirty_ = true;
    if (activeTab_ == ActiveTab::Servers) RenderSubscriptions();
    if (theme.isLight != lastThemeWasLight_) {
        lastThemeWasLight_ = theme.isLight;
        routingViewDirty_ = true;
        if (activeTab_ == ActiveTab::Routing) {
            RenderRoutingTab();
        }
        if (!displayedLogs_.empty()) {
            const auto snapshot = displayedLogs_;
            displayedLogs_.clear();
            UpdateLogViewerIncremental(snapshot);
        }
    }
}

void MainWindow::UpdateSessionTimerDisplay() {
    if (!SessionTimerText()) {
        return;
    }
    if (!connectedSince_.has_value()) {
        SessionTimerText().Text(L"00:00:00");
        return;
    }
    const auto secs = std::max<long long>(
        0,
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - *connectedSince_
        ).count()
    );
    const long long total = secs + static_cast<long long>(traffic_.seconds);
    const long long h = total / 3600;
    const long long m = (total % 3600) / 60;
    const long long s = total % 60;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld", h, m, s);
    SessionTimerText().Text(ToHString(buf));
}

void MainWindow::UpdateToggleStatusDots() {
    const bool busy = IsTunnelBusy();
    const bool tunOn = TunToggle() && TunToggle().IsOn();
    const bool proxyOn = ProxyToggle() && ProxyToggle().IsOn();
    const bool ksOn = KillSwitchToggle() && KillSwitchToggle().IsOn();

    if (TunStatusDot()) {
        TunStatusDot().Visibility(busy ? Visibility::Collapsed : Visibility::Visible);
        TunStatusDot().Fill(ThemeBrush(tunOn ? L"BusterEmeraldBrush" : L"BusterTextMutedBrush"));
    }
    if (ProxyStatusDot()) {
        ProxyStatusDot().Visibility(busy ? Visibility::Collapsed : Visibility::Visible);
        ProxyStatusDot().Fill(ThemeBrush(proxyOn ? L"BusterEmeraldBrush" : L"BusterTextMutedBrush"));
    }
    if (KillSwitchStatusDot()) {
        KillSwitchStatusDot().Visibility(busy ? Visibility::Collapsed : Visibility::Visible);
        KillSwitchStatusDot().Fill(ThemeBrush(ksOn ? L"BusterAccentBrush" : L"BusterTextMutedBrush"));
    }
}

void MainWindow::UpdateKillSwitchSplitHint() {
    if (!KillSwitchSplitHintPanel()) {
        return;
    }
    const bool ksOn = KillSwitchToggle() && KillSwitchToggle().IsOn();
    const bool hasDirectBypass = bypassRu_ || splitEnabled_;
    KillSwitchSplitHintPanel().Visibility((ksOn && hasDirectBypass) ? Visibility::Visible : Visibility::Collapsed);
}

void MainWindow::StopRepeatingAnimations() {
    ::BusterVPN::MotionHelper::SetAuraPulse(StatusDot(), false);
    ::BusterVPN::MotionHelper::SetHeroConnectingOrbit(HeroOrbitRing(), false, true);
    ::BusterVPN::MotionHelper::StopSpinSmoothly(IpRefreshIcon(), true);
}

void MainWindow::UpdateHeroVisualState() {
    const auto& theme = ::BusterVPN::ThemeManager::FindTheme(activeThemeId_);
    const auto lang = CurrentLang();
    const auto& s = ::BusterVPN::Localization::Strings(lang);

    const bool connected = EqualsIgnoreCase(currentStatus_, "connected");
    const bool connecting = EqualsIgnoreCase(currentStatus_, "connecting");
    const bool disconnecting = EqualsIgnoreCase(currentStatus_, "disconnecting");
    const bool transitioning = connecting || disconnecting;
    const bool errorState = EqualsIgnoreCase(currentStatus_, "error") || EqualsIgnoreCase(currentStatus_, "faulted");

    ::BusterVPN::ThemeManager::UpdateHeroButtonBrushes(
        RootGrid(),
        theme,
        connected,
        transitioning,
        errorState
    );
    ::BusterVPN::ThemeManager::UpdateHeroButtonVisuals(
        HeroOrbitArc(),
        HeroStateRim(),
        theme,
        connected,
        transitioning,
        errorState
    );

    if (HeroStateTitleText()) {
        if (connected) {
            HeroStateTitleText().Text(s.heroConnectedTitle);
            HeroStateSubtitleText().Text(s.heroClickToDisconnect);
        } else if (connecting) {
            HeroStateTitleText().Text(s.heroConnectingTitle);
            HeroStateSubtitleText().Text(s.statusQueryingText);
        } else if (disconnecting) {
            HeroStateTitleText().Text(s.heroDisconnectingTitle);
            HeroStateSubtitleText().Text(s.statusQueryingText);
        } else if (errorState) {
            HeroStateTitleText().Text(s.heroErrorTitle);
            HeroStateSubtitleText().Text(s.heroClickToConnect);
        } else {
            HeroStateTitleText().Text(s.heroConnectTitle);
            HeroStateSubtitleText().Text(s.heroClickToConnect);
        }
    }

    if (ConnectButton()) {
        ToolTipService::SetToolTip(
            ConnectButton(),
            box_value(connected ? s.disconnectBtn : s.connectBtn)
        );
    }

    const int crossfadeMs = (RootGrid() && RootGrid().IsLoaded()) ? 200 : 0;
    ::BusterVPN::MotionHelper::SetOpacitySmooth(HeroConnectedCore(), connected ? 1.0f : 0.0f, crossfadeMs);
    if (connected || transitioning) {
        ::BusterVPN::MotionHelper::SetOpacitySmooth(HeroHoverRim(), 0.0f, 140);
    }
    if (transitioning) {
        ::BusterVPN::MotionHelper::SetOpacitySmooth(HeroHoverFill(), 0.0f, 140);
    }

    const bool visible = !windowHidden_ && !windowMinimized_;
    ::BusterVPN::MotionHelper::SetHeroConnectingOrbit(HeroOrbitRing(), visible && transitioning, !visible);

    // Resolve active or selected profile for Hero server strip
    const ProfileEntry* target = nullptr;
    for (const auto& p : profiles_) {
        if (p.id == selectedProfileId_) {
            target = &p;
            break;
        }
    }
    if (target == nullptr && !profiles_.empty()) {
        target = &profiles_.front();
    }

    if (target != nullptr) {
        const std::string displayName = !activeProfileName_.empty() && connected
            ? CleanProfileDisplayName(activeProfileName_, target->countryCode)
            : CleanProfileDisplayName(target->name, target->countryCode);
        HeroServerNameText().Text(ToHString(displayName));

        std::wstring flagPath;
        if (!target->countryCode.empty()) {
            flagPath = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(
                L"flags\\" + ToLowerWideAscii(target->countryCode) + L".png"
            );
        }
        if (!flagPath.empty()) {
            HeroServerBrandHost().Visibility(Visibility::Collapsed);
            HeroServerBrandHost().Child(nullptr);
            HeroServerFlagBorder().Visibility(Visibility::Visible);
            if (auto bmp = ResolveCachedFlagBitmap(flagPath, 48, 32)) {
                if (HeroServerFlagBrush().ImageSource() != bmp) {
                    HeroServerFlagBrush().ImageSource(bmp);
                }
            }
        } else if (const auto brand = ::BusterVPN::AppIconHelper::ResolveServiceIcon(
                       target->name + " " + target->host);
                   brand.has_value()) {
            const bool isLight = ::BusterVPN::ThemeManager::FindTheme(activeThemeId_).isLight;
            HeroServerFlagBorder().Visibility(Visibility::Collapsed);
            HeroServerBrandHost().Child(
                ::BusterVPN::AppIconHelper::CreateIconElement(*brand, isLight, 16.0, false)
            );
            HeroServerBrandHost().Visibility(Visibility::Visible);
        } else {
            HeroServerBrandHost().Visibility(Visibility::Collapsed);
            HeroServerBrandHost().Child(nullptr);
            HeroServerFlagBorder().Visibility(Visibility::Visible);
            const std::wstring fallbackIcon = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(L"icons\\icon.png");
            if (auto bmp = ResolveCachedFlagBitmap(fallbackIcon, 48, 32)) {
                if (HeroServerFlagBrush().ImageSource() != bmp) {
                    HeroServerFlagBrush().ImageSource(bmp);
                }
            }
        }

        if (target->latencyMs > 0) {
            HeroServerPingText().Text(ToHString(std::to_string(target->latencyMs) + " ms"));
            if (target->latencyMs < 80) {
                HeroServerPingText().Foreground(ThemeBrush(L"BusterEmeraldBrush"));
            } else if (target->latencyMs < 160) {
                HeroServerPingText().Foreground(ThemeBrush(L"BusterAmberBrush"));
            } else {
                HeroServerPingText().Foreground(ThemeBrush(L"BusterRoseBrush"));
            }
        } else if (target->latencyMs < 0) {
            HeroServerPingText().Text(L"timeout");
            HeroServerPingText().Foreground(ThemeBrush(L"BusterRoseBrush"));
        } else {
            HeroServerPingText().Text(L"— ms");
            HeroServerPingText().Foreground(ThemeBrush(L"BusterTextMutedBrush"));
        }
    } else {
        HeroServerNameText().Text(s.heroNoServer);
        HeroServerPingText().Text(L"— ms");
        HeroServerPingText().Foreground(ThemeBrush(L"BusterTextMutedBrush"));
        HeroServerBrandHost().Visibility(Visibility::Collapsed);
        HeroServerBrandHost().Child(nullptr);
        HeroServerFlagBorder().Visibility(Visibility::Visible);
        const std::wstring fallbackIcon = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(L"icons\\icon.png");
        if (auto bmp = ResolveCachedFlagBitmap(fallbackIcon, 48, 32)) {
            HeroServerFlagBrush().ImageSource(bmp);
        }
    }

    UpdateSessionTimerDisplay();
}

void MainWindow::SyncPonyOverlayState() {
    const auto& theme = ::BusterVPN::ThemeManager::FindTheme(activeThemeId_);
    const bool shouldShow = mlpSecretUnlocked_ && mlpPonyCompanionEnabled_ && theme.isPony;
    ponyCompanion_.SetActivePony(theme.ponyId, theme.accentPrimary, theme.canFly, shouldShow);
}

void MainWindow::TriggerEasterEggFeedback(int clickCount) {
    ::BusterVPN::MotionHelper::PlayLogoClickPulse(BrandIconImage(), clickCount);
    if (easterEggResetTimer_) {
        easterEggResetTimer_.Stop();
        easterEggResetTimer_.Start();
    }
    if (clickCount >= 4 && clickCount <= 6) {
        VersionBadgeText().Text(winrt::hstring(L"✨ " + std::to_wstring(clickCount) + L"/7"));
        VersionBadgeBorder().BorderBrush(ThemeBrush(L"BusterAccentBrush"));
        VersionBadgeText().Foreground(ThemeBrush(L"BusterAccentBrush"));
        ::BusterVPN::MotionHelper::PlayCounterPillPop(VersionBadgeBorder());
    }
}

void MainWindow::ShowBannerToast(const std::wstring& message) {
    SecretToastText().Text(winrt::hstring(message));
    ::BusterVPN::MotionHelper::ShowToastAnimated(SecretToastBanner());
    if (toastHideTimer_) {
        toastHideTimer_.Stop();
        toastHideTimer_.Start();
    }
}

void MainWindow::OnBrandLogoClicked(IInspectable const&, PointerRoutedEventArgs const&) {
    const auto now = std::chrono::steady_clock::now();
    if (easterEggClicks_ == 0 ||
        std::chrono::duration_cast<std::chrono::milliseconds>(now - firstEasterEggClick_).count() > 3000) {
        easterEggClicks_ = 1;
        firstEasterEggClick_ = now;
    } else {
        easterEggClicks_ += 1;
    }

    if (easterEggClicks_ >= 1 && easterEggClicks_ <= 6) {
        TriggerEasterEggFeedback(easterEggClicks_);
        return;
    }

    if (easterEggClicks_ >= 7) {
        easterEggClicks_ = 0;
        if (easterEggResetTimer_) {
            easterEggResetTimer_.Stop();
        }
        VersionBadgeText().Text(::BusterVPN::AppVersionBadge);
        VersionBadgeBorder().BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
        VersionBadgeText().Foreground(ThemeBrush(L"BusterTextSecondaryBrush"));
        ::BusterVPN::MotionHelper::PlayCounterPillPop(VersionBadgeBorder());

        if (!mlpSecretUnlocked_) {
            mlpSecretUnlocked_ = true;
            if (activeThemeId_ == "sunset") {
                activeThemeId_ = "sunset-shimmer";
            }
            ApplyActiveTheme();
            RebuildThemesGrid();
            PersistSettingsFromUi();
        }

        const auto& activeTheme = ::BusterVPN::ThemeManager::FindTheme(activeThemeId_);
        ::BusterVPN::MotionHelper::PlayLogoUnlockCelebration(
            BrandIconImage(),
            EffectBurstCanvas(),
            activeTheme.accentPrimary
        );
        ponyCompanion_.TriggerUnlockGreeting();
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).mlpUnlockedToast);
    }
}

void MainWindow::OnMlpSecretToggled(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    mlpSecretUnlocked_ = MlpSecretToggle().IsOn();
    activeThemeId_ = ::BusterVPN::ThemeManager::ResolveActiveThemeId(activeThemeId_, mlpSecretUnlocked_);
    ApplyActiveTheme();
    RebuildThemesGrid();
    PersistSettingsFromUi();
}

void MainWindow::OnMlpCompanionToggled(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    mlpPonyCompanionEnabled_ = MlpCompanionToggle().IsOn();
    SyncPonyOverlayState();
    PersistSettingsFromUi();
}

void MainWindow::OnOpenImportClicked(IInspectable const&, RoutedEventArgs const&) {
    ImportModalStatusText().Visibility(Visibility::Collapsed);
    ::BusterVPN::MotionHelper::ShowModalAnimated(ImportModalOverlay(), ImportModalCard());
    if (!importSubMode_) {
        OnImportTabLinkClicked(nullptr, nullptr);
    } else {
        OnImportTabSubClicked(nullptr, nullptr);
    }
}

void MainWindow::OnCloseImportClicked(IInspectable const&, RoutedEventArgs const&) {
    ::BusterVPN::MotionHelper::HideModalAnimated(ImportModalOverlay(), ImportModalCard());
    ImportModalStatusText().Visibility(Visibility::Collapsed);
}

void MainWindow::OnImportTabLinkClicked(IInspectable const&, RoutedEventArgs const&) {
    importSubMode_ = false;
    ImportLinkPanel().Visibility(Visibility::Visible);
    ImportSubPanel().Visibility(Visibility::Collapsed);
    ImportTabLinkButton().Style(ThemeStyle(L"BusterPrimaryButtonStyle"));
    ImportTabSubButton().Style(ThemeStyle(L"BusterSecondaryButtonStyle"));
    ImportModalStatusText().Visibility(Visibility::Collapsed);
}

void MainWindow::OnImportTabSubClicked(IInspectable const&, RoutedEventArgs const&) {
    importSubMode_ = true;
    ImportLinkPanel().Visibility(Visibility::Collapsed);
    ImportSubPanel().Visibility(Visibility::Visible);
    ImportTabSubButton().Style(ThemeStyle(L"BusterPrimaryButtonStyle"));
    ImportTabLinkButton().Style(ThemeStyle(L"BusterSecondaryButtonStyle"));
    ImportModalStatusText().Visibility(Visibility::Collapsed);
}

void MainWindow::OnPasteClipboardClicked(IInspectable const&, RoutedEventArgs const&) {
    const std::string clip = ReadClipboardUtf8();
    if (clip.empty()) {
        ImportModalStatusText().Foreground(ThemeBrush(L"BusterAmberBrush"));
        ImportModalStatusText().Text(::BusterVPN::Localization::Strings(CurrentLang()).clipboardEmptyMsg);
        ImportModalStatusText().Visibility(Visibility::Visible);
        return;
    }
    ImportLinksInput().Text(ToHString(clip));
    ImportModalStatusText().Visibility(Visibility::Collapsed);
}

void MainWindow::OnSubmitImportLinkClicked(IInspectable const&, RoutedEventArgs const&) {
    if (importInFlight_.exchange(true)) {
        return;
    }
    const std::string payload = ToUtf8(ImportLinksInput().Text());
    ImportLinkSubmitButton().IsEnabled(false);
    ImportModalStatusText().Foreground(ThemeBrush(L"BusterTextSecondaryBrush"));
    ImportModalStatusText().Text(::BusterVPN::Localization::Strings(CurrentLang()).importingProfilesMsg);
    ImportModalStatusText().Visibility(Visibility::Visible);

    RunWorker([payload]() {
        const std::string envStr = ::BusterVPN::FfiBridge::ImportShareLinkJson(payload);
        return [envStr](MainWindow* self) {
            self->ImportLinkSubmitButton().IsEnabled(true);
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                const auto data = env.GetNamedObject(L"data");
                const uint32_t imported = static_cast<uint32_t>(data.GetNamedNumber(L"imported", 1));
                self->ImportLinksInput().Text(L"");
                ::BusterVPN::MotionHelper::HideModalAnimated(self->ImportModalOverlay(), self->ImportModalCard());
                self->LoadProfilesAndSettings();
                self->ShowBannerToast(::BusterVPN::Localization::FormatCountToast(self->CurrentLang(), "imported", imported));
            } else {
                const std::string err = env.HasKey(L"error")
                    ? ToUtf8(env.GetNamedString(L"error", L"Import failed"))
                    : envStr;
                self->ImportModalStatusText().Foreground(ThemeBrush(L"BusterRoseBrush"));
                self->ImportModalStatusText().Text(ToHString(err));
                self->ImportModalStatusText().Visibility(Visibility::Visible);
            }
        };
    }, &MainWindow::importInFlight_, [](MainWindow* self) {
        self->ImportLinkSubmitButton().IsEnabled(true);
        self->ImportSubSubmitButton().IsEnabled(true);
        self->ImportModalStatusText().Text(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

void MainWindow::OnSubmitImportSubClicked(IInspectable const&, RoutedEventArgs const&) {
    if (importInFlight_.exchange(true)) {
        return;
    }
    const std::string url = ToUtf8(ImportSubUrlInput().Text());
    const std::string name = ToUtf8(ImportSubNameInput().Text());
    ImportSubSubmitButton().IsEnabled(false);
    ImportModalStatusText().Foreground(ThemeBrush(L"BusterTextSecondaryBrush"));
    ImportModalStatusText().Text(::BusterVPN::Localization::Strings(CurrentLang()).loadingSubMsg);
    ImportModalStatusText().Visibility(Visibility::Visible);

    RunWorker([url, name]() {
        const std::string envStr = ::BusterVPN::FfiBridge::AddSubscriptionJson(url, name);
        return [envStr](MainWindow* self) {
            self->ImportSubSubmitButton().IsEnabled(true);
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                const auto data = env.GetNamedObject(L"data");
                const uint32_t imported = static_cast<uint32_t>(data.GetNamedNumber(L"imported", 0));
                self->ImportSubUrlInput().Text(L"");
                self->ImportSubNameInput().Text(L"");
                ::BusterVPN::MotionHelper::HideModalAnimated(self->ImportModalOverlay(), self->ImportModalCard());
                self->LoadProfilesAndSettings();
                self->LoadSubscriptionsAsync();
                self->ShowBannerToast(::BusterVPN::Localization::FormatCountToast(self->CurrentLang(), "sub_added", imported));
            } else {
                const std::string err = env.HasKey(L"error")
                    ? ToUtf8(env.GetNamedString(L"error", L"Subscription fetch failed"))
                    : envStr;
                self->ImportModalStatusText().Foreground(ThemeBrush(L"BusterRoseBrush"));
                self->ImportModalStatusText().Text(ToHString(err));
                self->ImportModalStatusText().Visibility(Visibility::Visible);
            }
        };
    }, &MainWindow::importInFlight_, [](MainWindow* self) {
        self->ImportLinkSubmitButton().IsEnabled(true);
        self->ImportSubSubmitButton().IsEnabled(true);
        self->ImportModalStatusText().Text(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

bool MainWindow::IsTunnelBusy() const {
    return EqualsIgnoreCase(currentStatus_, "connected") ||
           EqualsIgnoreCase(currentStatus_, "connecting") ||
           EqualsIgnoreCase(currentStatus_, "disconnecting");
}

void MainWindow::ShowError(const std::string& message) {
    ErrorBanner().Text(ToHString(message));
    ErrorBannerCard().Visibility(Visibility::Visible);
}

void MainWindow::ShowErrorW(const std::wstring& message) {
    ErrorBanner().Text(winrt::hstring(message));
    ErrorBannerCard().Visibility(Visibility::Visible);
}

void MainWindow::ClearError() {
    ErrorBanner().Text(L"");
    ErrorBannerCard().Visibility(Visibility::Collapsed);
}

void MainWindow::SetWindowMinimizedState(bool minimized) {
    if (minimized == windowMinimized_) {
        if (!minimized && !windowHidden_ && PonyOverlayCanvas()) {
            ponyCompanion_.UpdateBounds(
                PonyOverlayCanvas().ActualWidth(),
                PonyOverlayCanvas().ActualHeight()
            );
        }
        return;
    }

    windowMinimized_ = minimized;
    if (minimized) {
        ipStarted_ = false;
        if (resizeDebounceTimer_) resizeDebounceTimer_.Stop();
        if (statusTimer_) statusTimer_.Stop();
        if (sessionTimer_) sessionTimer_.Stop();
        if (ipRefreshTimer_) ipRefreshTimer_.Stop();
        StopRepeatingAnimations();
        ponyCompanion_.SetPaused(true);
    } else if (!windowHidden_) {
        ShowStorageWarning();
        PollServiceStatus();
        ponyCompanion_.SetPaused(false);
        if (PonyOverlayCanvas()) {
            ponyCompanion_.UpdateBounds(
                PonyOverlayCanvas().ActualWidth(),
                PonyOverlayCanvas().ActualHeight()
            );
        }
        SyncAllSlidingPills(true);
        const bool pulseActive = EqualsIgnoreCase(currentStatus_, "connected") ||
                                 EqualsIgnoreCase(currentStatus_, "connecting") ||
                                 EqualsIgnoreCase(currentStatus_, "disconnecting");
        ::BusterVPN::MotionHelper::SetAuraPulse(StatusDot(), pulseActive);
        UpdateHeroVisualState();
        if (EqualsIgnoreCase(currentStatus_, "connected") && sessionTimer_) {
            UpdateSessionTimerDisplay();
            sessionTimer_.Start();
        }
        if (statusTimer_) {
            statusTimer_.Start();
        }
        ScheduleResizeLayoutUpdate();
    }
}

void MainWindow::HideToTray() {
    windowHidden_ = true;
    ipStarted_ = false;
    if (resizeDebounceTimer_) {
        resizeDebounceTimer_.Stop();
    }
    if (statusTimer_) {
        statusTimer_.Stop();
    }
    if (sessionTimer_) {
        sessionTimer_.Stop();
    }
    if (ipRefreshTimer_) {
        ipRefreshTimer_.Stop();
    }
    ipAutoRetryPending_ = false;
    StopRepeatingAnimations();
    if (!ipFetchInFlight_.load() && ExternalIpRefreshButton()) {
        ExternalIpRefreshButton().IsEnabled(true);
    }
    ponyCompanion_.SetPaused(true);
    if (auto win = AppWindow()) {
        win.Hide();
    }
}

void MainWindow::RestoreAndFocusWindow() {
    if (explicitQuitRequested_) {
        return;
    }
    const bool wasHidden = windowHidden_;
    windowHidden_ = false;
    windowMinimized_ = false;
    ShowStorageWarning();
    if (auto appWin = AppWindow()) {
        if (auto presenter = appWin.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>()) {
            if (presenter.State() == winrt::Microsoft::UI::Windowing::OverlappedPresenterState::Minimized) {
                presenter.Restore();
            }
        }
        if (wasHidden || !appWin.IsVisible()) {
            appWin.Show();
        }
    }
    if (hwnd_ != nullptr && IsWindow(hwnd_) != FALSE) {
        ShowWindow(hwnd_, IsIconic(hwnd_) != FALSE ? SW_RESTORE : SW_SHOW);
    }
    Activate();
    if (hwnd_ != nullptr && IsWindow(hwnd_) != FALSE) {
        SetForegroundWindow(hwnd_);
        if (GetForegroundWindow() != hwnd_) {
            SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetForegroundWindow(hwnd_);
        }
    }
    UpdateTitleBarChrome();
    SyncAllSlidingPills(true);
    ponyCompanion_.SetPaused(false);
    if (PonyOverlayCanvas()) {
        ponyCompanion_.UpdateBounds(
            PonyOverlayCanvas().ActualWidth(),
            PonyOverlayCanvas().ActualHeight()
        );
    }
    const bool pulseActive = EqualsIgnoreCase(currentStatus_, "connected") ||
                             EqualsIgnoreCase(currentStatus_, "connecting") ||
                             EqualsIgnoreCase(currentStatus_, "disconnecting");
    ::BusterVPN::MotionHelper::SetAuraPulse(StatusDot(), pulseActive);
    UpdateHeroVisualState();
    if (EqualsIgnoreCase(currentStatus_, "connected") && sessionTimer_) {
        UpdateSessionTimerDisplay();
        sessionTimer_.Start();
    }
    if (statusTimer_) {
        statusTimer_.Start();
    }
    PollServiceStatus();
    if (activeTab_ == ActiveTab::Main) {
        SearchBox().Focus(FocusState::Programmatic);
    }
}

// Only the continuation touches XAML. The pool holds a weak window and plain
// input data, so closing the window cannot strand a worker with a raw this.
void MainWindow::RunWorker(std::function<UiTask()> work, BusyFlag flag, UiTask failed) {
    auto weak = get_weak();
    auto finish = [weak, flag, failed](UiTask done) noexcept {
        if (auto self = weak.get()) {
            if (flag) (self.get()->*flag).store(false);
            if (self->explicitQuitRequested_) return;
            try {
                if (done) {
                    done(self.get());
                    return;
                }
            } catch (...) {
                ::BusterVPN::StartupLog::Info("Worker completion failed");
            }
            try {
                if (failed) failed(self.get());
                else self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
            } catch (...) {
                ::BusterVPN::StartupLog::Info("Worker recovery failed");
            }
        }
    };
    try {
        auto queue = DispatcherQueue();
        Windows::System::Threading::ThreadPool::RunAsync([queue, finish, work = std::move(work)](auto const&) {
            UiTask done;
            try {
                done = work();
            } catch (...) {
                ::BusterVPN::StartupLog::Info("Background operation failed");
            }
            try {
                queue.TryEnqueue([finish, done = std::move(done)] { finish(done); });
            } catch (...) {
                // A closed dispatcher no longer owns interactive controls.
            }
        });
    } catch (...) {
        finish({});
    }
}

void MainWindow::LoadProfilesAndSettings() {
    const auto seq = ++loadSeq_;
    const auto saved = settingsSaveGate_->latestSeq.load();
    const bool readSettings = !savePending_;
    RunWorker([seq, saved, readSettings] {
        auto settings = readSettings ? ::BusterVPN::FfiBridge::LoadSettingsJson() : std::string{};
        auto profiles = ::BusterVPN::FfiBridge::FuzzySearchProfilesJson("");
        auto warnings = ::BusterVPN::FfiBridge::TakeStorageWarningsJson();
        return [seq, saved, profiles = std::move(profiles), settings = std::move(settings),
                warnings = std::move(warnings)](MainWindow* self) {
            JsonArray list;
            if (JsonArray::TryParse(ToHString(warnings), list) && list.Size()) self->storageWarning_ = true;
            if (seq == self->loadSeq_) {
                const bool current = !self->savePending_ && saved == self->settingsSaveGate_->latestSeq.load();
                self->ApplyLoadedData(profiles, current ? settings : std::string{});
            }
            self->ShowStorageWarning();
        };
    });
}

void MainWindow::InitializeFeatureControls() {
    auto weak = get_weak();
    subscriptionTimer_ = DispatcherQueue().CreateTimer();
    subscriptionTimer_.Interval(std::chrono::hours(1));
    subscriptionTimer_.Tick([weak](auto const&, auto const&) {
        if (auto self = weak.get()) self->RefreshSubscriptions(false);
    });
    AutoSubsToggle().Toggled([weak](auto const&, auto const&) {
        if (auto self = weak.get(); self && !self->suppressToggleEvents_) {
            self->autoRefresh_ = self->AutoSubsToggle().IsOn();
            self->SubsInterval().IsEnabled(self->autoRefresh_);
            if (!self->autoRefresh_) self->subscriptionTimer_.Stop();
            self->PersistSettingsFromUi();
        }
    });
    SubsInterval().SelectionChanged([weak](auto const&, auto const&) {
        if (auto self = weak.get(); self && !self->suppressToggleEvents_) {
            const auto idx = static_cast<size_t>(self->SubsInterval().SelectedIndex());
            if (idx >= self->intervals_.size()) return;
            self->hours_ = self->intervals_[idx];
            self->PersistSettingsFromUi();
        }
    });
    AdBlockToggle().Toggled([weak](auto const& sender, auto const& args) {
        if (auto self = weak.get()) self->OnNetworkToggleChanged(sender, args);
    });
    DnsSelector().SelectionChanged([weak](auto const&, auto const&) {
        if (auto self = weak.get(); self && !self->suppressToggleEvents_ && !self->IsTunnelBusy()) {
            const auto index = static_cast<size_t>(self->DnsSelector().SelectedIndex());
            if (index >= DnsNames.size()) return;
            self->applyingDns_ = false;
            self->editingDns_ = index == 4;
            self->CustomDnsPanel().Visibility(self->editingDns_ ? Visibility::Visible : Visibility::Collapsed);
            self->DnsError().Visibility(Visibility::Collapsed);
            if (!self->editingDns_) {
                self->dnsPreset_ = DnsNames[index];
                self->PersistSettingsFromUi();
            }
        }
    });
    ApplyDnsButton().Click([weak](auto const&, auto const&) {
        if (auto self = weak.get(); self && !self->IsTunnelBusy() && self->DnsSelector().SelectedIndex() == 4) {
            auto text = ToUtf8(self->CustomDnsInput().Text());
            std::replace(text.begin(), text.end(), ',', ' ');
            std::istringstream input(text);
            self->customDns_.clear();
            for (std::string value; input >> value;) self->customDns_.push_back(value);
            self->dnsPreset_ = "Custom";
            self->editingDns_ = true;
            self->applyingDns_ = true;
            self->DnsError().Visibility(Visibility::Collapsed);
            self->PersistSettingsFromUi();
        }
    });
    ExportZipButton().Click([weak](auto const&, auto const&) {
        if (auto self = weak.get()) self->ExportDiagnostics();
    });
}

void MainWindow::LocalizeFeatures() {
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    using Microsoft::UI::Xaml::Automation::AutomationProperties;
    AutoSubsLabel().Text(s.autoSubs);
    AdBlockLabel().Text(s.adBlock);
    MissingAdsHint().Text(s.missingAds);
    DnsHelp().Text(s.dnsHelp);
    DnsLockHint().Text(s.lockHint);
    ApplyDnsButton().Content(box_value(s.applyDns));
    ExportZipButton().Content(box_value(s.exportZip));
    TrafficUnavailable().Text(s.tunOnly);
    SpeedLabel().Text(s.speed);
    TotalsLabel().Text(s.session);
    AutomationProperties::SetName(SubsInterval(), s.interval);
    AutomationProperties::SetName(AutoSubsToggle(), s.autoSubs);
    AutomationProperties::SetName(AdBlockToggle(), s.adBlock);
    AutomationProperties::SetName(CustomDnsInput(), s.dnsHelp);
    ToolTipService::SetToolTip(SubsInterval(), box_value(s.interval));
    const bool suppressed = std::exchange(suppressToggleEvents_, true);
    intervals_ = { 6, 12, 24, 48, 72 };
    if (std::find(intervals_.begin(), intervals_.end(), hours_) == intervals_.end()) {
        intervals_.push_back(hours_);
        std::sort(intervals_.begin(), intervals_.end());
    }
    SubsInterval().Items().Clear();
    for (const int hour : intervals_) {
        SubsInterval().Items().Append(box_value(hstring(std::to_wstring(hour) + s.hours)));
        if (hour == hours_) SubsInterval().SelectedIndex(static_cast<int32_t>(SubsInterval().Items().Size() - 1));
    }
    SubsInterval().IsEnabled(autoRefresh_);
    DnsSelector().Items().Clear();
    const wchar_t* labels[] = { s.dnsDefault, L"Cloudflare (1.1.1.1)", L"Quad9 (9.9.9.9)", L"AdGuard (94.140.14.14)", s.dnsCustom };
    int32_t selected = 0;
    for (size_t i = 0; i < DnsNames.size(); ++i) {
        DnsSelector().Items().Append(box_value(hstring(labels[i])));
        if (dnsPreset_ == DnsNames[i]) selected = static_cast<int32_t>(i);
    }
    if (editingDns_) selected = 4;
    DnsSelector().SelectedIndex(selected);
    CustomDnsPanel().Visibility(selected == 4 ? Visibility::Visible : Visibility::Collapsed);
    suppressToggleEvents_ = suppressed;
}

void MainWindow::LoadCapabilities() {
    RunWorker([seq = ++capsSeq_] {
        auto raw = ::BusterVPN::FfiBridge::GetFeatureCapabilitiesJson();
        return [seq, raw = std::move(raw)](MainWindow* self) {
            if (seq != self->capsSeq_) return;
            const auto data = JsonObject::Parse(ToHString(raw));
            self->MissingAdsHint().Visibility(data.GetNamedBoolean(L"adblock_ruleset_present", false)
                ? Visibility::Collapsed : Visibility::Visible);
        };
    });
}

void MainWindow::UpdateRefreshTimer() {
    if (!autoRefresh_ || explicitQuitRequested_) {
        subscriptionTimer_.Stop();
    } else if (!subscriptionTimer_.IsRunning()) {
        subscriptionTimer_.Start();
        RefreshSubscriptions(false);
    }
}

void MainWindow::RefreshSubscriptions(bool forceAll, std::string id) {
    const bool scheduled = !forceAll && id.empty();
    if (explicitQuitRequested_ || (scheduled && !autoRefresh_) || refreshingSubs_.exchange(true)) return;
    RefreshAllSubsButton().IsEnabled(false);
    SubscriptionsListPanel().IsHitTestVisible(false);
    auto restore = [](MainWindow* self) {
        self->RefreshAllSubsButton().IsEnabled(true);
        self->SubscriptionsListPanel().IsHitTestVisible(true);
    };
    RunWorker([id, forceAll, scheduled, restore] {
        auto result = id.empty() ? ::BusterVPN::FfiBridge::RefreshDueSubscriptionsJson(forceAll)
                                 : ::BusterVPN::FfiBridge::UpdateSubscriptionJson(id);
        return [raw = std::move(result), single = !id.empty(), scheduled, restore](MainWindow* self) {
            restore(self);
            auto env = JsonObject::Parse(ToHString(raw));
            const auto& s = ::BusterVPN::Localization::Strings(self->CurrentLang());
            if (!env.GetNamedBoolean(L"ok", false)) {
                self->ShowErrorW(env.GetNamedString(L"error", s.workerError).c_str());
                self->LoadSubscriptionsAsync();
                return;
            }
            const auto count = single ? 1u : static_cast<uint32_t>(env.GetNamedNumber(L"updated"));
            const auto failures = single ? JsonArray{} : env.GetNamedArray(L"failed");
            if (scheduled && count == 0 && !failures.Size()) return;
            self->LoadProfilesAndSettings();
            self->LoadSubscriptionsAsync();
            auto message = s.updatedSubs + std::to_wstring(count);
            if (failures.Size()) {
                message += std::wstring(L" · ") + s.failedSubs + std::to_wstring(failures.Size());
                message += L" (" + std::wstring(failures.GetObjectAt(0).GetNamedString(L"name").c_str()).substr(0, 60) + L")";
            }
            if (!self->windowHidden_ && !self->windowMinimized_) self->ShowBannerToast(message);
        };
    }, &MainWindow::refreshingSubs_, [restore](MainWindow* self) {
        restore(self);
        self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

void MainWindow::ExportDiagnostics() {
    if (exportingZip_.exchange(true)) return;
    ExportZipButton().IsEnabled(false);
    RunWorker([] {
        const auto env = JsonObject::Parse(ToHString(::BusterVPN::FfiBridge::ExportDiagnosticsZipJson(nullptr)));
        const auto path = env.GetNamedString(L"path", L"");
        const auto error = env.GetNamedString(L"error", L"");
        if (env.GetNamedBoolean(L"ok", false) && !path.empty()) {
            // A PIDL bypasses shell argument parsing, including quotes in untrusted paths.
            PIDLIST_ABSOLUTE item{};
            if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr))) {
                SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
                CoTaskMemFree(item);
            }
        }
        return [path, error](MainWindow* self) {
            self->ExportZipButton().IsEnabled(true);
            const auto& s = ::BusterVPN::Localization::Strings(self->CurrentLang());
            if (!path.empty()) self->ShowBannerToast(std::wstring(s.savedZip) + path.c_str());
            else self->ShowErrorW(error.empty() ? s.workerError : error.c_str());
        };
    }, &MainWindow::exportingZip_, [](MainWindow* self) {
        self->ExportZipButton().IsEnabled(true);
        self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

void MainWindow::ShowStorageWarning() {
    if (!storageWarning_ || windowHidden_ || windowMinimized_ || lastSettingsJson_.empty()) return;
    storageWarning_ = false;
    ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).quarantine);
}

void MainWindow::ApplyLoadedData(const std::string& profilesEnvelope, const std::string& settingsEnvelope) {
    const bool first = lastSettingsJson_.empty();
    JsonObject parsedProfiles;
    if (JsonObject::TryParse(ToHString(profilesEnvelope), parsedProfiles) &&
        parsedProfiles.GetNamedBoolean(L"ok", false)) {
        profiles_.clear();
        const auto data = parsedProfiles.GetNamedObject(L"data");
        const auto arr = data.GetNamedArray(L"matches");
        for (uint32_t i = 0; i < arr.Size(); ++i) {
            const auto m = arr.GetObjectAt(i);
            const auto obj = m.GetNamedObject(L"profile");
            ProfileEntry entry;
            entry.id = ToUtf8(obj.GetNamedString(L"id", L""));
            entry.name = ToUtf8(obj.GetNamedString(L"name", L"Unnamed"));
            entry.protocol = ToUtf8(m.GetNamedString(L"protocol", L"xray"));
            if (m.HasKey(L"country_code") &&
                m.Lookup(L"country_code").ValueType() == JsonValueType::String) {
                entry.countryCode = ToUtf8(m.GetNamedString(L"country_code", L""));
            }
            if (obj.HasKey(L"host") && obj.Lookup(L"host").ValueType() == JsonValueType::String) {
                entry.host = ToUtf8(obj.GetNamedString(L"host", L""));
            }
            entry.port = static_cast<uint16_t>(obj.GetNamedNumber(L"port", 0));
            entry.group = ToUtf8(obj.GetNamedString(L"group", L""));
            entry.isFavorite = obj.GetNamedBoolean(L"is_favorite", false);
            if (obj.HasKey(L"last_latency_ms") &&
                obj.Lookup(L"last_latency_ms").ValueType() == JsonValueType::Number) {
                entry.latencyMs = static_cast<int64_t>(obj.GetNamedNumber(L"last_latency_ms", 0));
            }
            profiles_.push_back(std::move(entry));
        }
        if (selectedProfileId_.empty() && !profiles_.empty()) {
            selectedProfileId_ = profiles_.front().id;
        }
        if (filteredProfiles_.empty()) {
            filteredProfiles_ = profiles_;
        }
        if (serversSearchActive_ && ServersSearchBox()) {
            RunServersTabSearch(ToUtf8(ServersSearchBox().Text()));
        }
    }

    JsonObject parsedSettings;
    if (JsonObject::TryParse(ToHString(settingsEnvelope), parsedSettings) &&
        parsedSettings.GetNamedBoolean(L"ok", false)) {
        const auto settingsObj = parsedSettings.GetNamedObject(L"data");
        const bool changed = first || lastSettingsJson_ != ToUtf8(settingsObj.Stringify());
        lastSettingsJson_ = ToUtf8(settingsObj.Stringify());
        suppressToggleEvents_ = true;
        AdBlockToggle().IsOn(settingsObj.GetNamedBoolean(L"adblock_enabled", false));
        autoRefresh_ = settingsObj.GetNamedBoolean(L"auto_update_subscriptions", false);
        AutoSubsToggle().IsOn(autoRefresh_);
        hours_ = static_cast<int>(std::clamp(Counter(settingsObj, L"subscription_update_interval_hours", 24), 1.0, 168.0));
        dnsPreset_ = SafeJsonString(settingsObj, L"dns_preset", "Default");
        customDns_.clear();
        // Keep URL paths, ordering and duplicates intact. Only split-tunnel lists normalize .exe names.
        const auto servers = settingsObj.GetNamedArray(L"custom_dns_servers", JsonArray{});
        for (uint32_t i = 0; i < servers.Size(); ++i) {
            customDns_.push_back(ToUtf8(servers.GetStringAt(i)));
        }
        if (changed && !editingDns_) {
            std::string text;
            for (const auto& ip : customDns_) text += (text.empty() ? "" : ", ") + ip;
            CustomDnsInput().Text(ToHString(text));
        }
        TunToggle().IsOn(settingsObj.GetNamedBoolean(L"is_tun_enabled", false));
        ProxyToggle().IsOn(settingsObj.GetNamedBoolean(L"is_system_proxy_enabled", true));
        KillSwitchToggle().IsOn(settingsObj.GetNamedBoolean(L"kill_switch", false));
        AutoConnectBootToggle().IsOn(settingsObj.GetNamedBoolean(L"auto_connect_service_boot", false));
        AutostartWindowsToggle().IsOn(settingsObj.GetNamedBoolean(L"start_with_windows", false));
        MinimizeToTrayToggle().IsOn(settingsObj.GetNamedBoolean(L"minimize_to_tray", true));
        hideIp_ = settingsObj.GetNamedBoolean(L"hide_ip", false);
        mlpSecretUnlocked_ = settingsObj.GetNamedBoolean(L"mlp_secret_unlocked", false);
        mlpPonyCompanionEnabled_ = settingsObj.GetNamedBoolean(L"mlp_pony_companion_enabled", true);
        activeLanguage_ = ToUtf8(settingsObj.GetNamedString(L"language", L"ru"));

        bypassLan_ = settingsObj.GetNamedBoolean(L"bypass_local_networks", true);
        bypassRu_ = settingsObj.GetNamedBoolean(L"bypass_ru", true);
        blockQuic_ = settingsObj.GetNamedBoolean(L"block_quic", false);

        splitEnabled_ = false;
        splitMode_ = "bypass_selected";
        splitBypassApps_.clear();
        splitProxyApps_.clear();
        if (settingsObj.HasKey(L"split_tunneling") &&
            settingsObj.Lookup(L"split_tunneling").ValueType() == JsonValueType::Object) {
            const auto st = settingsObj.GetNamedObject(L"split_tunneling");
            splitEnabled_ = st.GetNamedBoolean(L"enabled", false);
            if (st.HasKey(L"mode") && st.Lookup(L"mode").ValueType() == JsonValueType::String) {
                splitMode_ = ToUtf8(st.GetNamedString(L"mode", L"bypass_selected"));
            }
            splitBypassApps_ = ReadExecutableList(st, L"bypass_apps");
            splitProxyApps_ = ReadExecutableList(st, L"proxy_apps");
            const auto legacyApps = ReadExecutableList(st, L"apps");
            if (splitMode_ == "proxy_selected") {
                if (splitProxyApps_.empty() && !legacyApps.empty()) {
                    splitProxyApps_ = legacyApps;
                }
            } else {
                splitMode_ = "bypass_selected";
                if (splitBypassApps_.empty() && !legacyApps.empty()) {
                    splitBypassApps_ = legacyApps;
                }
            }
        }

        routingRules_.clear();
        if (settingsObj.HasKey(L"routing_rules") &&
            settingsObj.Lookup(L"routing_rules").ValueType() == JsonValueType::Array) {
            const auto arr = settingsObj.GetNamedArray(L"routing_rules");
            for (uint32_t i = 0; i < arr.Size(); ++i) {
                if (arr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                const auto obj = arr.GetObjectAt(i);
                RoutingRuleEntry rule;
                rule.id = SafeJsonString(obj, L"id");
                if (rule.id.empty()) rule.id = GenerateUuidV4();
                rule.value = SafeJsonString(obj, L"value");
                rule.matchType = SafeJsonString(obj, L"match_type", "domainSuffix");
                rule.action = SafeJsonString(obj, L"action", "proxy");
                rule.enabled = obj.HasKey(L"enabled") && obj.Lookup(L"enabled").ValueType() == JsonValueType::Boolean
                    ? obj.GetNamedBoolean(L"enabled", true)
                    : true;
                rule.createdAtUtc = SafeJsonString(obj, L"created_at_utc");
                if (rule.createdAtUtc.empty()) rule.createdAtUtc = CurrentUtcIso8601();
                if (!rule.value.empty()) {
                    routingRules_.push_back(std::move(rule));
                }
            }
        }

        SplitTunnelEnabledToggle().IsOn(splitEnabled_);
        BypassLanToggle().IsOn(bypassLan_);
        BypassRuToggle().IsOn(bypassRu_);
        BlockQuicToggle().IsOn(blockQuic_);
        suppressToggleEvents_ = false;

        if (splitEnabled_ && splitMode_ == "proxy_selected") {
            activePresetId_ = "selected_services";
        } else if (bypassRu_) {
            activePresetId_ = "all_except_ru";
        } else {
            activePresetId_ = "all_traffic";
        }

        if (settingsObj.HasKey(L"accent_theme") &&
            settingsObj.Lookup(L"accent_theme").ValueType() == JsonValueType::String) {
            activeThemeId_ = ToUtf8(settingsObj.GetNamedString(L"accent_theme", L"cyber-indigo"));
        }
        activeThemeId_ = ::BusterVPN::ThemeManager::ResolveActiveThemeId(activeThemeId_, mlpSecretUnlocked_);
        UpdateLanguageButtons(true);
        UpdatePresetButtonStyles(true);
        if (changed) {
            ApplyLanguage(activeLanguage_);
            ApplyActiveTheme();
            UpdateRefreshTimer();
        }
        if (first && !GetEnvironmentVariableW(L"BUSTERVPN_DATA_DIR", nullptr, 0)) ReadUpdateResult();
    } else if (!settingsEnvelope.empty()) {
        ShowErrorW(::BusterVPN::Localization::Strings(CurrentLang()).workerError);
    }
    RunFuzzySearch(ToUtf8(SearchBox().Text()));
    RenderExternalIpBar();
    UpdateHeroVisualState();
    UpdateToggleStatusDots();
    UpdateKillSwitchSplitHint();
    serversViewDirty_ = true;
    routingViewDirty_ = true;
    if (activeTab_ == ActiveTab::Servers) {
        RenderServersPage();
    } else if (activeTab_ == ActiveTab::Routing) {
        RenderRoutingTab();
    }
}

void MainWindow::RenderExternalIpBar() {
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    ExternalIpEyeIcon().Glyph(hideIp_ ? L"\uED1A" : L"\uE7B3");
    ToolTipService::SetToolTip(
        ExternalIpEyeButton(),
        box_value(hideIp_ ? s.showIpTooltip : s.hideIpTooltip)
    );

    const bool connected = EqualsIgnoreCase(currentStatus_, "connected");
    const bool showSplitPill = connected && splitEnabled_ && splitMode_ == "proxy_selected";
    if (ExternalSplitBadgeBorder()) {
        ExternalSplitBadgeBorder().Visibility(showSplitPill ? Visibility::Visible : Visibility::Collapsed);
        if (ExternalSplitBadgeText()) {
            ExternalSplitBadgeText().Text(s.externalSplitBadge);
        }
    }

    const bool refreshPending = ipFetchInFlight_.load() || (ipRefreshTimer_ && ipRefreshTimer_.IsRunning());
    if (externalIp_.empty()) {
        if (refreshPending) {
            ExternalIpValueText().Text(s.externalIpLoading);
            ExternalIpValueText().Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        } else if (externalIpError_) {
            ExternalIpValueText().Text(s.externalIpProxyFailed);
            ExternalIpValueText().Foreground(ThemeBrush(L"BusterRoseBrush"));
        } else {
            ExternalIpValueText().Text(s.externalIpUnknown);
            ExternalIpValueText().Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        }
    } else {
        ExternalIpValueText().Text(ToHString(hideIp_ ? MaskIpAddress(externalIp_) : externalIp_));
        ExternalIpValueText().Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
    }

    std::string meta;
    if (!externalCountry_.empty()) {
        meta = externalCountry_;
    }
    if (!externalIsp_.empty()) {
        if (!meta.empty()) meta += " · ";
        meta += externalIsp_;
    }
    ExternalIpMetaText().Text(ToHString(meta));

    std::wstring flagPath;
    if (!externalCountryCode_.empty()) {
        flagPath = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(
            L"flags\\" + ToLowerWideAscii(externalCountryCode_) + L".png"
        );
    }
    if (flagPath.empty()) {
        flagPath = ::BusterVPN::ThemeManager::ResolveLocalAssetPath(L"icons\\icon.png");
    }
    if (auto bmp = ResolveCachedFlagBitmap(flagPath, 48, 32)) {
        if (ExternalIpFlagBrush().ImageSource() != bmp) {
            ExternalIpFlagBrush().ImageSource(bmp);
        }
    }

    if (hasLeakSnapshot_) {
        ExternalLeakBadgesPanel().Visibility(Visibility::Visible);
        ExternalDnsBadgeText().Text(dnsLeaking_ ? s.dnsLeakBadge : s.dnsOkBadge);
        ExternalDnsBadgeText().Foreground(ThemeBrush(dnsLeaking_ ? L"BusterRoseBrush" : L"BusterEmeraldBrush"));
        ExternalWebRtcBadgeText().Text(webrtcLeaking_ ? s.webrtcLeakBadge : s.webrtcOkBadge);
        ExternalWebRtcBadgeText().Foreground(ThemeBrush(webrtcLeaking_ ? L"BusterRoseBrush" : L"BusterEmeraldBrush"));
    } else {
        ExternalLeakBadgesPanel().Visibility(Visibility::Collapsed);
    }
}

void MainWindow::RefreshExternalIpAsync(bool allowRetry) {
    if (windowHidden_ || windowMinimized_ || !statusKnown_ || (IsTunnelBusy() && !EqualsIgnoreCase(currentStatus_, "connected"))) return;
    const bool connected = EqualsIgnoreCase(currentStatus_, "connected");
    if (connected && activeHttpPort_ == 0) {
        // Never fall back to a direct non-proxy check while VPN is connected.
        externalIp_.clear();
        externalCountry_.clear();
        externalCountryCode_.clear();
        externalIsp_.clear();
        hasLeakSnapshot_ = false;
        externalIpError_ = true;
        if (allowRetry && ipRefreshTimer_) {
            ipAutoRetryPending_ = false;
            ipRefreshTimer_.Stop();
            ipRefreshTimer_.Interval(std::chrono::milliseconds(2000));
            ipRefreshTimer_.Start();
            if (!windowHidden_ && !windowMinimized_) {
                ::BusterVPN::MotionHelper::StartSpin(IpRefreshIcon(), 720);
            }
            if (ExternalIpRefreshButton()) {
                ExternalIpRefreshButton().IsEnabled(false);
            }
        } else {
            ::BusterVPN::MotionHelper::StopSpinSmoothly(IpRefreshIcon());
            if (ExternalIpRefreshButton()) {
                ExternalIpRefreshButton().IsEnabled(true);
            }
        }
        RenderExternalIpBar();
        return;
    }

    const uint64_t gen = ipFetchGen_.fetch_add(1) + 1;
    ipFetchInFlight_.store(true);
    externalIpError_ = false;
    if (!windowHidden_ && !windowMinimized_) {
        ::BusterVPN::MotionHelper::StartSpin(IpRefreshIcon(), 720);
    }
    if (ExternalIpRefreshButton()) {
        ExternalIpRefreshButton().IsEnabled(false);
    }
    RenderExternalIpBar();
    const uint16_t port = connected ? activeHttpPort_ : 0;
    RunWorker([port, connected, allowRetry, gen]() {
        const std::string envStr = ::BusterVPN::FfiBridge::FetchDiagnosticsJson(port);
        return [envStr, connected, allowRetry, gen](MainWindow* self) {
            if (gen != self->ipFetchGen_.load()) {
                return;
            }
            self->ipFetchInFlight_.store(false);
            // Discard stale lookup if tunnel connection state changed while request was in flight.
            const bool stillConnected = EqualsIgnoreCase(self->currentStatus_, "connected");
            if (stillConnected != connected) {
                if (!(self->ipRefreshTimer_ && self->ipRefreshTimer_.IsRunning())) {
                    ::BusterVPN::MotionHelper::StopSpinSmoothly(self->IpRefreshIcon());
                    if (self->ExternalIpRefreshButton()) {
                        self->ExternalIpRefreshButton().IsEnabled(true);
                    }
                }
                self->RenderExternalIpBar();
                return;
            }

            bool gotIp = false;
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                const auto data = env.GetNamedObject(L"data");
                if (data.HasKey(L"ip_info") &&
                    data.Lookup(L"ip_info").ValueType() == JsonValueType::Object) {
                    const auto info = data.GetNamedObject(L"ip_info");
                    const std::string ip = ToUtf8(info.GetNamedString(L"ip", L""));
                    if (!ip.empty()) {
                        gotIp = true;
                        self->externalIp_ = ip;
                        self->externalCountry_ = ToUtf8(info.GetNamedString(L"country", L""));
                        self->externalCountryCode_ = ToUtf8(info.GetNamedString(L"country_code", L""));
                        self->externalIsp_ = ToUtf8(info.GetNamedString(L"isp", L""));
                        self->externalIpError_ = false;
                    }
                }
                if (gotIp &&
                    data.HasKey(L"dns_leak") &&
                    data.Lookup(L"dns_leak").ValueType() == JsonValueType::Object &&
                    data.HasKey(L"webrtc_leak") &&
                    data.Lookup(L"webrtc_leak").ValueType() == JsonValueType::Object) {
                    self->hasLeakSnapshot_ = true;
                    self->dnsLeaking_ = data.GetNamedObject(L"dns_leak").GetNamedBoolean(L"is_leaking", false);
                    self->webrtcLeaking_ = data.GetNamedObject(L"webrtc_leak").GetNamedBoolean(L"is_leaking", false);
                }
            }

            bool retryScheduled = false;
            if (!gotIp) {
                if (connected) {
                    self->externalIp_.clear();
                    self->externalCountry_.clear();
                    self->externalCountryCode_.clear();
                    self->externalIsp_.clear();
                    self->hasLeakSnapshot_ = false;
                    self->externalIpError_ = true;
                    if (allowRetry && self->ipRefreshTimer_) {
                        retryScheduled = true;
                        self->ipAutoRetryPending_ = false;
                        self->ipRefreshTimer_.Stop();
                        self->ipRefreshTimer_.Interval(std::chrono::milliseconds(2000));
                        self->ipRefreshTimer_.Start();
                    }
                } else {
                    self->externalIpError_ = false;
                }
            }

            if (!retryScheduled) {
                ::BusterVPN::MotionHelper::StopSpinSmoothly(self->IpRefreshIcon());
                if (self->ExternalIpRefreshButton()) {
                    self->ExternalIpRefreshButton().IsEnabled(true);
                }
            }
            self->RenderExternalIpBar();
            if (gotIp) {
                ::BusterVPN::MotionHelper::PlayFadeSwap(self->ExternalIpValueText(), 0.4f, 180);
            }
        };
    }, nullptr, [gen](MainWindow* self) {
        if (self->ipFetchGen_.load() != gen) return;
        self->ipFetchInFlight_.store(false);
        self->externalIpError_ = true;
        self->ExternalIpRefreshButton().IsEnabled(true);
        ::BusterVPN::MotionHelper::StopSpinSmoothly(self->IpRefreshIcon());
        self->RenderExternalIpBar();
    });
}

void MainWindow::OnToggleHideIpClicked(IInspectable const&, RoutedEventArgs const&) {
    hideIp_ = !hideIp_;
    RenderExternalIpBar();
    ::BusterVPN::MotionHelper::PlayMicroPop(ExternalIpEyeIcon(), 140);
    ::BusterVPN::MotionHelper::PlayFadeSwap(ExternalIpValueText(), 0.45f, 140);
    PersistSettingsFromUi();
}

void MainWindow::OnRefreshExternalIpClicked(IInspectable const&, RoutedEventArgs const&) {
    if (ipFetchInFlight_.load()) {
        return;
    }
    if (ipRefreshTimer_ && ipRefreshTimer_.IsRunning()) {
        ipRefreshTimer_.Stop();
        ipAutoRetryPending_ = false;
    }
    RefreshExternalIpAsync(false);
}

void MainWindow::LoadSubscriptionsAsync() {
    RunWorker([seq = ++subSeq_]() {
        const std::string envStr = ::BusterVPN::FfiBridge::LoadSubscriptionsJson();
        return [seq, envStr](MainWindow* self) {
            if (seq != self->subSeq_) return;
            JsonObject env;
            if (!JsonObject::TryParse(ToHString(envStr), env) ||
                !env.GetNamedBoolean(L"ok", false)) {
                return;
            }
            self->subscriptions_.clear();
            const auto arr = env.GetNamedArray(L"data");
            for (uint32_t i = 0; i < arr.Size(); ++i) {
                const auto obj = arr.GetObjectAt(i);
                SubscriptionEntry sub;
                sub.id = ToUtf8(obj.GetNamedString(L"id", L""));
                sub.title = ToUtf8(obj.GetNamedString(L"title", L"Subscription"));
                sub.nodeCount = static_cast<uint32_t>(obj.GetNamedNumber(L"node_count", 0));
                if (obj.HasKey(L"last_error") &&
                    obj.Lookup(L"last_error").ValueType() == JsonValueType::String) {
                    sub.lastError = ToUtf8(obj.GetNamedString(L"last_error", L""));
                }
                sub.usedBytes = Counter(obj, L"upload_bytes") + Counter(obj, L"download_bytes");
                sub.totalBytes = Counter(obj, L"total_bytes");
                sub.remainingBytes = Counter(obj, L"remaining_bytes", std::max(0.0, sub.totalBytes - sub.usedBytes));
                const auto expiry = Counter(obj, L"expire_unix");
                if (expiry < 32503680000.0) sub.expiry = static_cast<int64_t>(expiry);
                sub.expired = obj.GetNamedBoolean(L"is_expired", false);
                self->subscriptions_.push_back(std::move(sub));
            }
            self->subscriptionsDirty_ = true;
            if (self->activeTab_ == ActiveTab::Servers) {
                self->RenderSubscriptions();
            }
        };
    });
}

void MainWindow::RenderTraffic() {
    const bool connected = EqualsIgnoreCase(currentStatus_, "connected");
    SessionTimerPill().Visibility(connected ? Visibility::Visible : Visibility::Collapsed);
    TrafficStrip().Visibility(connected ? Visibility::Visible : Visibility::Collapsed);
    if (!connected) return;
    const bool en = CurrentLang() == ::BusterVPN::AppLang::En;
    const auto visible = traffic_.available ? Visibility::Visible : Visibility::Collapsed;
    SpeedPanel().Visibility(visible);
    TotalsPanel().Visibility(visible);
    TrafficUnavailable().Visibility(traffic_.available ? Visibility::Collapsed : Visibility::Visible);
    if (traffic_.available) {
        SpeedText().Text(hstring(L"↓ " + FormatTraffic(traffic_.rxSpeed, en, true) + L"  ↑ " + FormatTraffic(traffic_.txSpeed, en, true)));
        TotalsText().Text(hstring(L"↓ " + FormatTraffic(traffic_.rx, en) + L"  ↑ " + FormatTraffic(traffic_.tx, en)));
    }
}

void MainWindow::ApplyStatusToUi(const std::string& status, const std::string& activeProfile) {
    const std::string prevStatus = currentStatus_;
    currentStatus_ = status;
    activeProfileName_ = activeProfile;
    const bool busy = IsTunnelBusy() || !statusKnown_;
    sessionObserved_ |= IsTunnelBusy() || serviceKillSwitchActive_;
    settingsSaveGate_->busy.store(busy);
    if (!EqualsIgnoreCase(status, "connected")) traffic_ = {};
    RenderTraffic();
    AdBlockToggle().IsEnabled(!busy);
    DnsSelector().IsEnabled(!busy);
    CustomDnsInput().IsEnabled(!busy);
    ApplyDnsButton().IsEnabled(!busy);
    AdBlockLock().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);
    DnsLock().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);
    DnsLockHint().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);
    const auto lang = CurrentLang();
    const auto& s = ::BusterVPN::Localization::Strings(lang);

    if (EqualsIgnoreCase(status, "connected")) {
        if (!connectedSince_.has_value()) {
            connectedSince_ = std::chrono::steady_clock::now();
        }
        if (sessionTimer_ && !windowHidden_ && !windowMinimized_ && !sessionTimer_.IsRunning()) {
            sessionTimer_.Start();
        }
    } else {
        connectedSince_.reset();
        if (sessionTimer_) {
            sessionTimer_.Stop();
        }
    }

    std::wstring label = ::BusterVPN::Localization::StatusLabel(lang, status);
    if (!activeProfile.empty()) {
        label += L" · " + ::BusterVPN::Utf8ToWide(CleanProfileDisplayName(activeProfile, ""));
    }
    const winrt::hstring nextLabel(label);
    if (StatusText().Text() != nextLabel) {
        StatusText().Text(nextLabel);
        ScheduleResizeLayoutUpdate();
    }

    const bool connected = EqualsIgnoreCase(status, "connected");
    const bool transitioning = EqualsIgnoreCase(status, "connecting") ||
                               EqualsIgnoreCase(status, "disconnecting");
    const bool errorState = EqualsIgnoreCase(status, "error") || EqualsIgnoreCase(status, "faulted");

    if (connected) {
        StatusDot().Fill(ThemeBrush(L"BusterEmeraldBrush"));
    } else if (transitioning) {
        StatusDot().Fill(ThemeBrush(L"BusterAmberBrush"));
    } else if (errorState) {
        StatusDot().Fill(ThemeBrush(L"BusterRoseBrush"));
    } else {
        StatusDot().Fill(ThemeBrush(L"BusterTextMutedBrush"));
    }
    ::BusterVPN::MotionHelper::SetAuraPulse(StatusDot(), !windowHidden_ && !windowMinimized_ && (connected || transitioning));
    RoutingReconnectBanner().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);

    TunToggle().IsEnabled(!busy);
    ProxyToggle().IsEnabled(!busy);
    KillSwitchToggle().IsEnabled(!busy);
    TunToggleCard().Opacity(busy ? 0.55 : 1.0);
    ProxyToggleCard().Opacity(busy ? 0.55 : 1.0);
    KillSwitchToggleCard().Opacity(busy ? 0.55 : 1.0);
    TunLockIcon().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);
    ProxyLockIcon().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);
    KillSwitchLockIcon().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);
    NetworkLockHintPanel().Visibility(busy ? Visibility::Visible : Visibility::Collapsed);

    if (busy) {
        const auto lockTip = box_value(s.lockHint);
        ToolTipService::SetToolTip(TunToggleCard(), lockTip);
        ToolTipService::SetToolTip(ProxyToggleCard(), lockTip);
        ToolTipService::SetToolTip(KillSwitchToggleCard(), lockTip);
    } else {
        ToolTipService::SetToolTip(TunToggleCard(), box_value(s.tunTooltip));
        ToolTipService::SetToolTip(ProxyToggleCard(), box_value(s.proxyTooltip));
        ToolTipService::SetToolTip(KillSwitchToggleCard(), box_value(s.killSwitchTooltip));
    }

    ConnectButton().IsEnabled(!transitioning && !actionInFlight_.load());
    UpdateHeroVisualState();
    UpdateToggleStatusDots();
    UpdateKillSwitchSplitHint();

    ::BusterVPN::TrayConnectionVisual visual = ::BusterVPN::TrayConnectionVisual::Disconnected;
    if (connected) {
        visual = ::BusterVPN::TrayConnectionVisual::Connected;
    } else if (transitioning) {
        visual = ::BusterVPN::TrayConnectionVisual::Connecting;
    } else if (errorState) {
        visual = ::BusterVPN::TrayConnectionVisual::Error;
    }
    trayAndHotkey_.UpdateStatus(visual, L"BusterVPN — " + label);

    if (EqualsIgnoreCase(status, "connected") && !EqualsIgnoreCase(prevStatus, "connected")) {
        // Clear stale pre-VPN ISP IP immediately and wait 1200ms for sing-box inbound warmup.
        ipFetchGen_.fetch_add(1);
        ipFetchInFlight_.store(false);
        externalIp_.clear();
        externalCountry_.clear();
        externalCountryCode_.clear();
        externalIsp_.clear();
        hasLeakSnapshot_ = false;
        externalIpError_ = false;
        if (ipRefreshTimer_ && !windowHidden_ && !windowMinimized_) {
            ipAutoRetryPending_ = true;
            ipRefreshTimer_.Stop();
            ipRefreshTimer_.Interval(std::chrono::milliseconds(1200));
            ipRefreshTimer_.Start();
            if (!windowHidden_ && !windowMinimized_) {
                ::BusterVPN::MotionHelper::StartSpin(IpRefreshIcon(), 720);
            }
            if (ExternalIpRefreshButton()) {
                ExternalIpRefreshButton().IsEnabled(false);
            }
        } else {
            RefreshExternalIpAsync(true);
        }
        RenderExternalIpBar();
    } else if (EqualsIgnoreCase(status, "disconnected") && (EqualsIgnoreCase(prevStatus, "connected") || EqualsIgnoreCase(prevStatus, "disconnecting") || EqualsIgnoreCase(prevStatus, "connecting"))) {
        ipFetchGen_.fetch_add(1);
        ipFetchInFlight_.store(false);
        if (ipRefreshTimer_) {
            ipRefreshTimer_.Stop();
        }
        ipAutoRetryPending_ = false;
        activeHttpPort_ = 0;
        externalIpError_ = false;
        hasLeakSnapshot_ = false;
        RefreshExternalIpAsync(false);
    } else {
        RenderExternalIpBar();
    }

    if (EqualsIgnoreCase(status, "error") && !EqualsIgnoreCase(prevStatus, "error")) {
        const std::wstring detail = tunnelError_.empty()
            ? std::wstring(s.tunnelErrorBody) : ::BusterVPN::Utf8ToWide(tunnelError_);
        trayAndHotkey_.ShowNotification(s.tunnelErrorTitle, detail, true);
        ShowErrorW(detail);
    } else if (EqualsIgnoreCase(prevStatus, "connected") &&
               EqualsIgnoreCase(status, "disconnected") &&
               !actionInFlight_.load()) {
        trayAndHotkey_.ShowNotification(s.tunnelDropTitle, s.tunnelDropBody, false);
    }
}

UIElement MainWindow::BuildProfileRowElement(const ProfileEntry& entry, bool compactMainView) {
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    Grid row;
    row.Padding(ThicknessHelper::FromLengths(8, 7, 8, 7));
    row.ColumnSpacing(10);

    ColumnDefinition favCol;
    favCol.Width(GridLengthHelper::Auto());
    ColumnDefinition flagCol;
    flagCol.Width(GridLengthHelper::Auto());
    ColumnDefinition titleCol;
    titleCol.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
    ColumnDefinition protoCol;
    protoCol.Width(GridLengthHelper::Auto());
    ColumnDefinition pingCol;
    pingCol.Width(GridLengthHelper::Auto());
    ColumnDefinition actionCol;
    actionCol.Width(GridLengthHelper::Auto());
    row.ColumnDefinitions().Append(favCol);
    row.ColumnDefinitions().Append(flagCol);
    row.ColumnDefinitions().Append(titleCol);
    row.ColumnDefinitions().Append(protoCol);
    row.ColumnDefinitions().Append(pingCol);
    row.ColumnDefinitions().Append(actionCol);

    auto weak = get_weak();
    const std::string profId = entry.id;

    Button favBtn;
    favBtn.Padding(ThicknessHelper::FromLengths(5, 2, 5, 2));
    favBtn.Background(SolidColorBrush(winrt::Windows::UI::Color{ 0, 0, 0, 0 }));
    favBtn.BorderThickness(ThicknessHelper::FromUniformLength(0));
    favBtn.Content(box_value(entry.isFavorite ? L"★" : L"☆"));
    favBtn.Foreground(entry.isFavorite ? ThemeBrush(L"BusterAmberBrush") : ThemeBrush(L"BusterTextMutedBrush"));
    ToolTipService::SetToolTip(favBtn, box_value(s.favoriteTooltip));
    favBtn.Click([weak, profId](auto const&, auto const&) {
        if (auto self = weak.get()) {
            self->ToggleFavoriteProfile(profId);
        }
    });
    Grid::SetColumn(favBtn, 0);
    row.Children().Append(favBtn);

    Border serverIcon = CreateServerIconElement(
        entry.countryCode,
        entry.name + " " + entry.host,
        24.0,
        16.0,
        5.0
    );
    Grid::SetColumn(serverIcon, 1);
    row.Children().Append(serverIcon);

    StackPanel titleStack;
    titleStack.VerticalAlignment(VerticalAlignment::Center);
    titleStack.Spacing(1);
    TextBlock nameBlock;
    nameBlock.Text(ToHString(CleanProfileDisplayName(entry.name, entry.countryCode)));
    nameBlock.FontFamily(bodyFont_);
    nameBlock.FontWeight(Windows::UI::Text::FontWeights::Normal());
    nameBlock.FontSize(11.5);
    nameBlock.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
    nameBlock.TextTrimming(TextTrimming::CharacterEllipsis);
    titleStack.Children().Append(nameBlock);

    if (!compactMainView && !entry.host.empty()) {
        TextBlock hostBlock;
        hostBlock.Text(ToHString(entry.host + ":" + std::to_string(entry.port)));
        hostBlock.FontFamily(bodyLightFont_);
        hostBlock.FontWeight(Windows::UI::Text::FontWeights::Normal());
        hostBlock.FontSize(10.5);
        hostBlock.Foreground(ThemeBrush(L"BusterTextMutedBrush"));
        hostBlock.TextTrimming(TextTrimming::CharacterEllipsis);
        titleStack.Children().Append(hostBlock);
    }
    Grid::SetColumn(titleStack, 2);
    row.Children().Append(titleStack);

    Border protoPill;
    protoPill.Padding(ThicknessHelper::FromLengths(8, 3, 8, 3));
    protoPill.CornerRadius(CornerRadiusHelper::FromUniformRadius(10));
    protoPill.Background(ThemeBrush(L"BusterCardAltBrush"));
    protoPill.BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
    protoPill.BorderThickness(ThicknessHelper::FromUniformLength(1));
    protoPill.BackgroundSizing(BackgroundSizing::OuterBorderEdge);
    protoPill.UseLayoutRounding(true);
    protoPill.VerticalAlignment(VerticalAlignment::Center);

    TextBlock protoText;
    protoText.Text(ToHString(entry.protocol));
    protoText.FontFamily(bodyMediumFont_);
    protoText.FontWeight(Windows::UI::Text::FontWeights::Normal());
    protoText.FontSize(10.5);
    protoText.Foreground(ThemeBrush(L"BusterTextSecondaryBrush"));
    protoPill.Child(protoText);
    Grid::SetColumn(protoPill, 3);
    row.Children().Append(protoPill);

    Border pingBadge;
    pingBadge.Padding(ThicknessHelper::FromLengths(8, 3, 8, 3));
    pingBadge.CornerRadius(CornerRadiusHelper::FromUniformRadius(10));
    pingBadge.Background(ThemeBrush(L"BusterCardAltBrush"));
    pingBadge.UseLayoutRounding(true);
    pingBadge.VerticalAlignment(VerticalAlignment::Center);

    TextBlock pingText;
    pingText.FontFamily(bodyMediumFont_);
    pingText.FontWeight(Windows::UI::Text::FontWeights::Normal());
    pingText.FontSize(10.5);
    if (entry.latencyMs > 0) {
        pingText.Text(ToHString(std::to_string(entry.latencyMs) + " ms"));
        if (entry.latencyMs < 80) {
            pingText.Foreground(ThemeBrush(L"BusterEmeraldBrush"));
        } else if (entry.latencyMs < 160) {
            pingText.Foreground(ThemeBrush(L"BusterAmberBrush"));
        } else {
            pingText.Foreground(ThemeBrush(L"BusterRoseBrush"));
        }
    } else if (entry.latencyMs < 0) {
        pingText.Text(L"timeout");
        pingText.Foreground(ThemeBrush(L"BusterRoseBrush"));
    } else {
        pingText.Text(L"— ms");
        pingText.Foreground(ThemeBrush(L"BusterTextMutedBrush"));
    }
    pingBadge.Child(pingText);
    Grid::SetColumn(pingBadge, 4);
    row.Children().Append(pingBadge);

    StackPanel actions;
    actions.Orientation(Orientation::Horizontal);
    actions.Spacing(4);
    actions.VerticalAlignment(VerticalAlignment::Center);

    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    if (!compactMainView) {
        Button connBtn;
        connBtn.Style(secondaryStyle);
        connBtn.CornerRadius(CornerRadiusHelper::FromUniformRadius(8));
        connBtn.Padding(ThicknessHelper::FromLengths(8, 4, 8, 4));
        connBtn.FontSize(11.0);
        connBtn.Content(box_value(L"▶"));
        ToolTipService::SetToolTip(connBtn, box_value(s.connectRowTooltip));
        connBtn.Click([weak, profId](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->selectedProfileId_ = profId;
                self->ConnectProfileId(profId);
            }
        });
        actions.Children().Append(connBtn);
    }

    Button delBtn;
    delBtn.Style(secondaryStyle);
    delBtn.CornerRadius(CornerRadiusHelper::FromUniformRadius(8));
    delBtn.Padding(ThicknessHelper::FromLengths(8, 4, 8, 4));
    delBtn.FontSize(12.0);
    delBtn.Content(box_value(L"×"));
    delBtn.Foreground(ThemeBrush(L"BusterRoseBrush"));
    ToolTipService::SetToolTip(delBtn, box_value(s.deleteRowTooltip));
    delBtn.Click([weak, profId](auto const&, auto const&) {
        if (auto self = weak.get()) {
            self->DeleteProfileById(profId);
        }
    });
    actions.Children().Append(delBtn);

    Grid::SetColumn(actions, 5);
    row.Children().Append(actions);
    return row;
}

void MainWindow::RenderFilteredProfiles() {
    auto list = SearchResultsList();
    if (!list) {
        return;
    }
    list.Items().Clear();

    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    const bool noProfilesAtAll = profiles_.empty();
    const bool noMatches = filteredProfiles_.empty();

    if (noMatches) {
        list.Visibility(Visibility::Collapsed);
        EmptyStateMainCard().Visibility(Visibility::Visible);
        if (noProfilesAtAll) {
            EmptyStateMainTitle().Text(s.emptyMainTitle);
            EmptyStateMainSubtitle().Text(s.emptyMainSubtitle);
        } else {
            EmptyStateMainTitle().Text(s.emptySearchTitle);
            EmptyStateMainSubtitle().Text(s.emptySearchSubtitle);
        }
        return;
    }

    EmptyStateMainCard().Visibility(Visibility::Collapsed);
    list.Visibility(Visibility::Visible);

    int32_t selectedIdx = -1;
    for (size_t i = 0; i < filteredProfiles_.size(); ++i) {
        const auto& entry = filteredProfiles_[i];
        list.Items().Append(BuildProfileRowElement(entry, true));
        if (entry.id == selectedProfileId_) {
            selectedIdx = static_cast<int32_t>(i);
        }
    }
    if (selectedIdx >= 0) {
        list.SelectedIndex(selectedIdx);
    } else if (!filteredProfiles_.empty()) {
        list.SelectedIndex(0);
        selectedProfileId_ = filteredProfiles_.front().id;
    }
}

void MainWindow::RenderServersPage() {
    auto list = ServersPageList();
    if (!list) {
        return;
    }
    serversViewDirty_ = false;
    list.Items().Clear();

    const auto& source = serversSearchActive_ ? serversTabFilteredProfiles_ : profiles_;
    if (source.empty()) {
        list.Visibility(Visibility::Collapsed);
        EmptyStateServersCard().Visibility(profiles_.empty() ? Visibility::Visible : Visibility::Collapsed);
        return;
    }

    EmptyStateServersCard().Visibility(Visibility::Collapsed);
    list.Visibility(Visibility::Visible);
    for (const auto& entry : source) {
        list.Items().Append(BuildProfileRowElement(entry, false));
    }
}

void MainWindow::RenderSubscriptions() {
    auto panel = SubscriptionsListPanel();
    if (!panel) {
        return;
    }
    subscriptionsDirty_ = false;
    panel.Children().Clear();

    if (subscriptions_.empty()) {
        SubscriptionsCard().Visibility(Visibility::Collapsed);
        return;
    }
    SubscriptionsCard().Visibility(Visibility::Visible);

    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    auto weak = get_weak();
    for (const auto& sub : subscriptions_) {
        Border card;
        card.Padding(ThicknessHelper::FromLengths(12, 8, 12, 8));
        card.CornerRadius(CornerRadiusHelper::FromUniformRadius(12));
        card.Background(ThemeBrush(L"BusterCardAltBrush"));
        card.BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
        card.BorderThickness(ThicknessHelper::FromUniformLength(1));
        card.BackgroundSizing(BackgroundSizing::OuterBorderEdge);
        card.UseLayoutRounding(true);

        Grid row;
        row.ColumnSpacing(8);
        ColumnDefinition infoCol;
        infoCol.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        ColumnDefinition actionsCol;
        actionsCol.Width(GridLengthHelper::Auto());
        row.ColumnDefinitions().Append(infoCol);
        row.ColumnDefinitions().Append(actionsCol);

        StackPanel meta;
        TextBlock titleText;
        titleText.Text(ToHString(sub.title + " (" + std::to_string(sub.nodeCount) + ")"));
        titleText.FontFamily(bodySemiBoldFont_);
        titleText.FontWeight(Windows::UI::Text::FontWeights::Normal());
        titleText.FontSize(13.0);
        titleText.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        meta.Children().Append(titleText);

        titleText.TextTrimming(TextTrimming::CharacterEllipsis);
        meta.Spacing(3);
        const bool en = CurrentLang() == ::BusterVPN::AppLang::En;
        auto caption = [&](const std::wstring& text, const wchar_t* color) {
            TextBlock label;
            label.Text(hstring(text));
            label.FontFamily(bodyFont_);
            label.FontSize(11.5);
            label.Foreground(ThemeBrush(color));
            label.TextTrimming(TextTrimming::CharacterEllipsis);
            meta.Children().Append(label);
        };
        if (sub.totalBytes > 0) {
            caption(FormatTraffic(sub.usedBytes, en) + L" / " + FormatTraffic(sub.totalBytes, en) +
                L"   ·   " + s.remaining + FormatTraffic(sub.remainingBytes, en), L"BusterTextSecondaryBrush");
            ProgressBar bar;
            bar.Minimum(0);
            bar.Maximum(100);
            bar.Value(std::clamp(sub.usedBytes / sub.totalBytes * 100, 0.0, 100.0));
            bar.Foreground(ThemeBrush(sub.expired ? L"BusterExpiredBrush" : L"BusterAccentBrush"));
            bar.Background(ThemeBrush(L"BusterSubtleBorderBrush"));
            bar.HorizontalAlignment(HorizontalAlignment::Stretch);
            meta.Children().Append(bar);
        }
        if (sub.expiry > 0) {
            std::tm date{};
            const time_t expiry = sub.expiry;
            if (localtime_s(&date, &expiry) == 0) {
                wchar_t stamp[32]{};
                std::wcsftime(stamp, std::size(stamp), en ? L"%Y-%m-%d" : L"%d.%m.%Y", &date);
                StackPanel line;
                line.Orientation(Orientation::Horizontal);
                line.Spacing(8);
                TextBlock until;
                until.Text(hstring(std::wstring(s.expires) + stamp));
                until.FontFamily(bodyFont_);
                until.FontSize(11.5);
                until.Foreground(ThemeBrush(L"BusterTextSecondaryBrush"));
                line.Children().Append(until);
                if (sub.expired) {
                    Border badge;
                    badge.CornerRadius(CornerRadiusHelper::FromUniformRadius(7));
                    badge.Padding(ThicknessHelper::FromLengths(6, 0, 6, 0));
                    badge.BorderBrush(ThemeBrush(L"BusterExpiredBrush"));
                    badge.BorderThickness(ThicknessHelper::FromUniformLength(1));
                    TextBlock text;
                    text.Text(s.expired);
                    text.FontFamily(bodyMediumFont_);
                    text.FontSize(11);
                    text.Foreground(ThemeBrush(L"BusterExpiredBrush"));
                    badge.Child(text);
                    line.Children().Append(badge);
                }
                meta.Children().Append(line);
            }
        }
        if (!sub.lastError.empty()) caption(::BusterVPN::Utf8ToWide(sub.lastError), L"BusterExpiredBrush");
        Grid::SetColumn(meta, 0);
        row.Children().Append(meta);

        StackPanel btns;
        btns.Orientation(Orientation::Horizontal);
        btns.Spacing(4);
        btns.VerticalAlignment(VerticalAlignment::Center);

        const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
        const std::string subId = sub.id;
        Button refreshBtn;
        refreshBtn.Style(secondaryStyle);
        refreshBtn.Padding(ThicknessHelper::FromLengths(8, 4, 8, 4));
        refreshBtn.FontSize(11);
        refreshBtn.Content(box_value(L"↻"));
        ToolTipService::SetToolTip(refreshBtn, box_value(s.refreshSubTooltip));
        refreshBtn.Click([weak, subId](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->RefreshSubscriptionById(subId);
            }
        });
        btns.Children().Append(refreshBtn);

        Button deleteBtn;
        deleteBtn.Style(secondaryStyle);
        deleteBtn.Padding(ThicknessHelper::FromLengths(8, 4, 8, 4));
        deleteBtn.FontSize(11);
        deleteBtn.Foreground(ThemeBrush(L"BusterRoseBrush"));
        deleteBtn.Content(box_value(L"×"));
        ToolTipService::SetToolTip(deleteBtn, box_value(s.deleteSubTooltip));
        deleteBtn.Click([weak, subId](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->DeleteSubscriptionById(subId);
            }
        });
        btns.Children().Append(deleteBtn);

        Grid::SetColumn(btns, 1);
        row.Children().Append(btns);
        card.Child(row);
        panel.Children().Append(card);
    }
}

void MainWindow::ToggleFavoriteProfile(const std::string& profileId) {
    RunWorker([profileId]() {
        const std::string envStr = ::BusterVPN::FfiBridge::ToggleFavoriteProfileJson(profileId);
        return [envStr](MainWindow* self) {
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                self->LoadProfilesAndSettings();
            } else {
                self->ShowError(envStr);
            }
        };
    });
}

void MainWindow::DeleteProfileById(const std::string& profileId) {
    RunWorker([profileId]() {
        const std::string envStr = ::BusterVPN::FfiBridge::DeleteProfileJson(profileId);
        return [envStr, profileId](MainWindow* self) {
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                if (self->selectedProfileId_ == profileId) {
                    self->selectedProfileId_.clear();
                }
                self->LoadProfilesAndSettings();
                self->ShowBannerToast(::BusterVPN::Localization::Strings(self->CurrentLang()).profileDeletedToast);
            } else {
                self->ShowError(env.HasKey(L"error")
                    ? ToUtf8(env.GetNamedString(L"error", L"Delete failed"))
                    : envStr);
            }
        };
    });
}

void MainWindow::RefreshSubscriptionById(const std::string& subId) {
    RefreshSubscriptions(false, subId);
}

void MainWindow::DeleteSubscriptionById(const std::string& subId) {
    RunWorker([subId]() {
        const std::string envStr = ::BusterVPN::FfiBridge::DeleteSubscriptionJson(subId);
        return [envStr](MainWindow* self) {
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                self->LoadProfilesAndSettings();
                self->LoadSubscriptionsAsync();
                self->ShowBannerToast(::BusterVPN::Localization::Strings(self->CurrentLang()).subDeletedToast);
            } else {
                self->ShowError(envStr);
            }
        };
    });
}

void MainWindow::PollServiceStatus() {
    if (explicitQuitRequested_ || windowMinimized_ || windowHidden_ ||
        actionInFlight_.load() || pollInFlight_.exchange(true)) return;
    RunWorker([seq = statusSeq_] {
        ::BusterVPN::PipeClient client;
        auto res = client.GetStatus();
        const bool offline = !res.ok() && ServiceAbsentOrStopped();
        return [seq, res = std::move(res), offline](MainWindow* self) {
            if (self->actionInFlight_.load() || self->statusSeq_ != seq) return;
            if (!offline && !res.ok()) {
                self->statusKnown_ = false;
                self->ApplyStatusToUi(self->currentStatus_, self->activeProfileName_);
                return;
            }
            const auto obj = offline ? JsonObject{} : RequireServiceResult(res);
            const auto status = offline ? std::string("disconnected") : ToUtf8(obj.GetNamedString(L"status"));
            const bool connected = EqualsIgnoreCase(status, "connected");
            self->statusKnown_ = true;
            self->tunnelError_ = SafeJsonString(obj, L"tunnel_error");
            self->serviceKillSwitchActive_ = obj.GetNamedBoolean(L"kill_switch", false);
            const auto port = Counter(obj, L"http_port");
            self->activeHttpPort_ = connected && port <= 65535 ? static_cast<uint16_t>(port) : 0;
            self->traffic_ = { Counter(obj, L"rx_bytes"), Counter(obj, L"tx_bytes"),
                Counter(obj, L"rx_bytes_per_sec"), Counter(obj, L"tx_bytes_per_sec"),
                static_cast<uint64_t>(std::min(Counter(obj, L"connected_duration_secs"), 1.0e12)),
                obj.GetNamedBoolean(L"telemetry_available", false) };
            if (connected && obj.HasKey(L"connected_duration_secs")) self->connectedSince_ = std::chrono::steady_clock::now();
            self->ApplyStatusToUi(status, SafeJsonString(obj, L"active_profile"));
            if (!self->ipStarted_ && !self->windowHidden_ && !self->windowMinimized_ &&
                (connected || EqualsIgnoreCase(status, "disconnected"))) {
                self->ipStarted_ = true;
                if (!self->ipFetchInFlight_.load() && !self->ipRefreshTimer_.IsRunning()) self->RefreshExternalIpAsync();
            }
        };
    }, &MainWindow::pollInFlight_);
}

ScrollViewer MainWindow::EnsureLogsInnerScrollViewer() {
    if (!logsInnerScroller_ && LogsListView()) {
        logsInnerScroller_ = FindDescendantScrollViewer(LogsListView());
    }
    if (logsInnerScroller_ && !logsInnerScrollerHooked_) {
        logsInnerScrollerHooked_ = true;
        auto weak = get_weak();
        logsInnerScroller_.ViewChanged([weak](IInspectable const& s, ScrollViewerViewChangedEventArgs const& a) {
            if (auto self = weak.get()) {
                self->OnLogsScrollViewChanged(s, a);
            }
        });
    }
    return logsInnerScroller_;
}

void MainWindow::CopyLogLinesToClipboard(const std::vector<std::string>& lines) {
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    if (lines.empty()) {
        ShowBannerToast(s.logsEmptyToast);
        return;
    }
    std::string joined;
    joined.reserve(lines.size() * 96);
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) {
            joined += "\r\n";
        }
        joined += lines[i];
    }
    if (WriteClipboardUtf8(hwnd_, joined)) {
        ShowBannerToast(
            ::BusterVPN::Localization::FormatCountToast(
                CurrentLang(),
                "logs_copied",
                static_cast<uint32_t>(lines.size())
            )
        );
    }
}

void MainWindow::UpdateLogViewerIncremental(const std::vector<std::string>& sanitizedLines) {
    lastRawLogs_ = sanitizedLines;

    std::vector<std::string> visibleLines = sanitizedLines;
    if (!clearedLogBaseline_.empty()) {
        if (sanitizedLines == clearedLogBaseline_) {
            visibleLines.clear();
        } else if (sanitizedLines.size() > clearedLogBaseline_.size() &&
                   std::equal(clearedLogBaseline_.begin(), clearedLogBaseline_.end(), sanitizedLines.begin())) {
            visibleLines.assign(
                sanitizedLines.begin() + static_cast<std::ptrdiff_t>(clearedLogBaseline_.size()),
                sanitizedLines.end()
            );
        } else {
            // Check if the tail of clearedLogBaseline_ still appears inside a shifted ring buffer.
            const auto& lastCleared = clearedLogBaseline_.back();
            auto found = std::find(sanitizedLines.rbegin(), sanitizedLines.rend(), lastCleared);
            if (found != sanitizedLines.rend()) {
                const size_t cutIdx = static_cast<size_t>(std::distance(sanitizedLines.begin(), found.base()));
                visibleLines.assign(
                    sanitizedLines.begin() + static_cast<std::ptrdiff_t>(cutIdx),
                    sanitizedLines.end()
                );
            } else {
                clearedLogBaseline_.clear();
            }
        }
    }

    auto listView = LogsListView();
    if (!listView) {
        return;
    }

    if (visibleLines == displayedLogs_) {
        return;
    }

    auto scroller = EnsureLogsInnerScrollViewer();
    const double savedOffset = scroller ? scroller.VerticalOffset() : 0.0;

    // Check if new lines are a pure append onto displayedLogs_ (preserving scroll smoothly).
    bool pureAppend = !displayedLogs_.empty() && visibleLines.size() >= displayedLogs_.size();
    if (pureAppend) {
        for (size_t i = 0; i < displayedLogs_.size(); ++i) {
            if (visibleLines[i] != displayedLogs_[i]) {
                pureAppend = false;
                break;
            }
        }
    }

    const bool isLight = IsActiveThemeLight();
    auto makeLogRow = [this, isLight](const std::string& line) -> FrameworkElement {
        const auto badgeMatch = ::BusterVPN::AppIconHelper::ExtractLogBadge(line);

        TextBlock tb;
        tb.Text(ToHString(line));
        tb.FontFamily(monoFont_);
        tb.FontSize(11.0);
        tb.LineHeight(15.5);
        tb.TextWrapping(TextWrapping::Wrap);
        tb.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));

        if (!badgeMatch.has_value()) {
            tb.Tag(box_value(ToHString(line)));
            return tb;
        }

        Grid row;
        row.ColumnSpacing(6);
        row.Margin(ThicknessHelper::FromLengths(0, 1, 0, 1));
        row.Tag(box_value(ToHString(line)));
        ColumnDefinition badgeCol;
        badgeCol.Width(GridLengthHelper::Auto());
        ColumnDefinition textCol;
        textCol.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        row.ColumnDefinitions().Append(badgeCol);
        row.ColumnDefinitions().Append(textCol);

        Border pill;
        pill.Padding(ThicknessHelper::FromLengths(6, 2, 6, 2));
        pill.CornerRadius(CornerRadiusHelper::FromUniformRadius(8));
        pill.Background(ThemeBrush(L"BusterCardBrush"));
        pill.BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
        pill.BorderThickness(ThicknessHelper::FromUniformLength(1.0));
        pill.BackgroundSizing(BackgroundSizing::OuterBorderEdge);
        pill.UseLayoutRounding(true);
        pill.VerticalAlignment(VerticalAlignment::Top);

        StackPanel pillContent;
        pillContent.Orientation(Orientation::Horizontal);
        pillContent.Spacing(4);
        pillContent.VerticalAlignment(VerticalAlignment::Center);
        pillContent.Children().Append(
            ::BusterVPN::AppIconHelper::CreateIconElement(badgeMatch->icon, isLight, 13.0, false)
        );

        TextBlock badgeTxt;
        badgeTxt.Text(winrt::hstring(badgeMatch->badgeLabel));
        badgeTxt.FontFamily(bodySemiBoldFont_);
        badgeTxt.FontWeight(Windows::UI::Text::FontWeights::Normal());
        badgeTxt.FontSize(10.5);
        badgeTxt.VerticalAlignment(VerticalAlignment::Center);
        badgeTxt.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        pillContent.Children().Append(badgeTxt);

        pill.Child(pillContent);
        Grid::SetColumn(pill, 0);
        row.Children().Append(pill);

        tb.VerticalAlignment(VerticalAlignment::Center);
        Grid::SetColumn(tb, 1);
        row.Children().Append(tb);
        return row;
    };

    if (pureAppend) {
        for (size_t i = displayedLogs_.size(); i < visibleLines.size(); ++i) {
            listView.Items().Append(makeLogRow(visibleLines[i]));
        }
    } else {
        listView.Items().Clear();
        for (const auto& line : visibleLines) {
            listView.Items().Append(makeLogRow(line));
        }
    }

    displayedLogs_ = visibleLines;

    if (logsAutoScroll_) {
        programmaticLogScroll_ = true;
        if (listView.Items().Size() > 0) {
            listView.ScrollIntoView(listView.Items().GetAt(listView.Items().Size() - 1));
        } else if (auto sv = EnsureLogsInnerScrollViewer()) {
            sv.ChangeView(nullptr, sv.ScrollableHeight(), nullptr, true);
        }
        programmaticLogScroll_ = false;
    } else if (!pureAppend) {
        if (auto sv = EnsureLogsInnerScrollViewer()) {
            programmaticLogScroll_ = true;
            sv.UpdateLayout();
            sv.ChangeView(nullptr, std::min(savedOffset, sv.ScrollableHeight()), nullptr, true);
            programmaticLogScroll_ = false;
        }
    }
}

void MainWindow::OnLogsAutoScrollToggled(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    logsAutoScroll_ = LogsAutoScrollToggle().IsOn();
    if (logsAutoScroll_ && LogsListView() && LogsListView().Items().Size() > 0) {
        programmaticLogScroll_ = true;
        LogsListView().ScrollIntoView(LogsListView().Items().GetAt(LogsListView().Items().Size() - 1));
        programmaticLogScroll_ = false;
    }
}

void MainWindow::OnLogsCopyAllClicked(IInspectable const&, RoutedEventArgs const&) {
    CopyLogLinesToClipboard(displayedLogs_);
}

void MainWindow::OnLogsClearClicked(IInspectable const&, RoutedEventArgs const&) {
    clearedLogBaseline_ = lastRawLogs_;
    displayedLogs_.clear();
    if (LogsListView()) {
        LogsListView().Items().Clear();
    }
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    ShowBannerToast(s.logsClearedToast);
}

void MainWindow::OnCopySelectedLogsInvoked(
    KeyboardAccelerator const&,
    KeyboardAcceleratorInvokedEventArgs const& args
) {
    args.Handled(true);
    auto listView = LogsListView();
    if (!listView) {
        return;
    }
    const auto selected = listView.SelectedItems();
    if (selected.Size() == 0) {
        CopyLogLinesToClipboard(displayedLogs_);
        return;
    }

    std::unordered_set<void*> selectedAbis;
    selectedAbis.reserve(selected.Size());
    for (uint32_t i = 0; i < selected.Size(); ++i) {
        selectedAbis.insert(winrt::get_abi(selected.GetAt(i)));
    }

    // Preserve chronological order regardless of multi-select click order.
    std::vector<std::string> ordered;
    ordered.reserve(selected.Size());
    const auto allItems = listView.Items();
    const uint32_t count = allItems.Size();
    for (uint32_t i = 0; i < count; ++i) {
        auto item = allItems.GetAt(i);
        if (selectedAbis.find(winrt::get_abi(item)) != selectedAbis.end()) {
            if (i < displayedLogs_.size()) {
                ordered.push_back(displayedLogs_[i]);
            } else if (auto fe = item.try_as<FrameworkElement>()) {
                if (auto tag = fe.Tag().try_as<winrt::hstring>()) {
                    ordered.push_back(ToUtf8(*tag));
                }
            }
        }
    }
    CopyLogLinesToClipboard(ordered);
}

void MainWindow::OnLogsScrollBottomClicked(IInspectable const&, RoutedEventArgs const&) {
    if (!LogsListView()) return;
    logsAutoScroll_ = true;
    suppressToggleEvents_ = true;
    LogsAutoScrollToggle().IsOn(true);
    suppressToggleEvents_ = false;
    programmaticLogScroll_ = true;
    if (LogsListView().Items().Size() > 0) {
        LogsListView().ScrollIntoView(LogsListView().Items().GetAt(LogsListView().Items().Size() - 1));
    } else if (auto sv = EnsureLogsInnerScrollViewer()) {
        sv.ChangeView(nullptr, sv.ScrollableHeight(), nullptr, false);
    }
    programmaticLogScroll_ = false;
}

void MainWindow::OnLogsScrollViewChanged(IInspectable const&, ScrollViewerViewChangedEventArgs const&) {
    auto sv = EnsureLogsInnerScrollViewer();
    if (programmaticLogScroll_ || !sv) {
        return;
    }
    const double scrollable = sv.ScrollableHeight();
    const double offset = sv.VerticalOffset();
    const bool nearBottom = (scrollable <= 2.0) || (scrollable - offset <= 16.0);
    if (!nearBottom && logsAutoScroll_) {
        logsAutoScroll_ = false;
        suppressToggleEvents_ = true;
        LogsAutoScrollToggle().IsOn(false);
        suppressToggleEvents_ = false;
    }
}

void MainWindow::RefreshLogsAndMetrics() {
    if (metricsPending_.exchange(true)) return;
    RunWorker([]() {
        const auto mem = ::BusterVPN::SystemMetrics::SampleMemoryUsage();
        ::BusterVPN::PipeClient client;
        const auto logsRes = client.GetLogs();
        return [mem, logsRes](MainWindow* self) {
            if (self->windowHidden_ || self->windowMinimized_) return;
            const auto& s = ::BusterVPN::Localization::Strings(self->CurrentLang());
            char ramBuf[64]{};
            if (mem.singBox.running && mem.singBox.mb > 0.05) {
                std::snprintf(
                    ramBuf,
                    sizeof(ramBuf),
                    "· %.0fM · SB %.0fM",
                    mem.clientMb,
                    mem.singBox.mb
                );
            } else {
                std::snprintf(ramBuf, sizeof(ramBuf), "· %.0fM", mem.clientMb);
            }
            self->RamReadoutText().Text(ToHString(ramBuf));

            char clientBuf[32]{};
            std::snprintf(clientBuf, sizeof(clientBuf), "%.1f MB", mem.clientMb);
            const std::wstring detail =
                std::wstring(s.ramPrefix) + s.ramClientLabel + L" " +
                ::BusterVPN::Utf8ToWide(clientBuf) +
                L" · sing-box.exe " + ::BusterVPN::Utf8ToWide(FormatProcMemText(mem.singBox, false)) +
                L" · xray.exe " + ::BusterVPN::Utf8ToWide(FormatProcMemText(mem.xray, false));
            self->DetailedRamText().Text(winrt::hstring(detail));

            if (logsRes.ok()) {
                JsonObject resp;
                if (JsonObject::TryParse(ToHString(logsRes.responseLine), resp) &&
                    resp.HasKey(L"result") &&
                    resp.Lookup(L"result").ValueType() == JsonValueType::Array) {
                    const auto arr = resp.GetNamedArray(L"result");
                    std::vector<std::string> sanitized;
                    sanitized.reserve(arr.Size());
                    for (uint32_t i = 0; i < arr.Size(); ++i) {
                        const auto obj = arr.GetObjectAt(i);
                        const std::string clean = ::BusterVPN::SystemMetrics::SanitizeLogLine(
                            ToUtf8(obj.GetNamedString(L"text", L""))
                        );
                        if (!clean.empty()) {
                            sanitized.push_back(clean);
                        }
                    }
                    self->logRingBuffer_.ReplaceAll(std::move(sanitized));
                    self->UpdateLogViewerIncremental(self->logRingBuffer_.Snapshot());
                }
            }
        };
    }, &MainWindow::metricsPending_);
}

void MainWindow::RenderCoresStatus() {
    auto panel = CoresStatusPanel();
    if (!panel) {
        return;
    }
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    panel.Children().Clear();
    for (const auto& item : lastCoreItems_) {
        Grid line;
        ColumnDefinition nCol;
        nCol.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        ColumnDefinition sCol;
        sCol.Width(GridLengthHelper::Auto());
        line.ColumnDefinitions().Append(nCol);
        line.ColumnDefinitions().Append(sCol);

        TextBlock nameTxt;
        nameTxt.Text(ToHString(item.name));
        nameTxt.FontFamily(bodyFont_);
        nameTxt.FontWeight(Windows::UI::Text::FontWeights::Normal());
        nameTxt.FontSize(11.5);
        nameTxt.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        Grid::SetColumn(nameTxt, 0);
        line.Children().Append(nameTxt);

        TextBlock stateTxt;
        stateTxt.FontFamily(bodyMediumFont_);
        stateTxt.FontWeight(Windows::UI::Text::FontWeights::Normal());
        stateTxt.FontSize(12.0);
        if (item.present && item.hashMatches) {
            stateTxt.Text(s.coreReadyLabel);
            stateTxt.Foreground(ThemeBrush(L"BusterEmeraldBrush"));
        } else if (item.present) {
            stateTxt.Text(s.coreOutdatedLabel);
            stateTxt.Foreground(ThemeBrush(L"BusterAmberBrush"));
        } else {
            stateTxt.Text(s.coreMissingLabel);
            stateTxt.Foreground(ThemeBrush(L"BusterRoseBrush"));
        }
        Grid::SetColumn(stateTxt, 1);
        line.Children().Append(stateTxt);
        panel.Children().Append(line);
    }
}

void MainWindow::RefreshServiceAndCoresAsync(bool notify) {
    if (IsTunnelBusy() || updateInstallInFlight_.load() || actionInFlight_.load() || coreUpdateInFlight_.load() ||
        coreVerificationInFlight_.exchange(true)) {
        if (notify) ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).coreBusy);
        return;
    }
    const std::string coresDir = ResolveCoresDirectory();
    RunWorker([notify, coresDir]() {
        const std::string conflictsEnv = ::BusterVPN::FfiBridge::CheckConflictsJson(false);
        const std::string coresEnv = CoreServiceIdle() ? ::BusterVPN::FfiBridge::VerifyCoresJson(coresDir) : std::string{};
        return [notify, conflictsEnv, coresEnv](MainWindow* self) {
            const auto lang = self->CurrentLang();
            const auto& s = ::BusterVPN::Localization::Strings(lang);

            if (notify && coresEnv.empty()) self->ShowBannerToast(s.coreBusy);
            JsonObject cEnv;
            if (JsonObject::TryParse(ToHString(conflictsEnv), cEnv) &&
                cEnv.GetNamedBoolean(L"ok", false)) {
                const auto data = cEnv.GetNamedObject(L"data");
                std::string svcState = ToUtf8(data.GetNamedString(L"service_state", L"Unknown"));
                self->lastServiceState_ = svcState;
                self->ServiceStatusText().Text(
                    winrt::hstring(std::wstring(s.svcStatePrefix) + ::BusterVPN::Localization::ServiceStateLabel(lang, svcState))
                );
                if (EqualsIgnoreCase(svcState, "Running")) {
                    self->ServiceStatusDot().Fill(ThemeBrush(L"BusterEmeraldBrush"));
                } else if (EqualsIgnoreCase(svcState, "Stopped")) {
                    self->ServiceStatusDot().Fill(ThemeBrush(L"BusterAmberBrush"));
                } else {
                    self->ServiceStatusDot().Fill(ThemeBrush(L"BusterRoseBrush"));
                }

                std::vector<std::string> conflicts;
                if (data.HasKey(L"conflicting_processes") &&
                    data.Lookup(L"conflicting_processes").ValueType() == JsonValueType::Array) {
                    const auto arr = data.GetNamedArray(L"conflicting_processes");
                    for (uint32_t i = 0; i < arr.Size(); ++i) {
                        conflicts.push_back(ToUtf8(arr.GetStringAt(i)));
                    }
                }
                uint32_t activeKsRules = 0;
                if (data.HasKey(L"active_kill_switch_rules") &&
                    data.Lookup(L"active_kill_switch_rules").ValueType() == JsonValueType::Array) {
                    activeKsRules = data.GetNamedArray(L"active_kill_switch_rules").Size();
                }
                uint32_t orphanedKsRules = 0;
                if (data.HasKey(L"orphaned_kill_switch_rules") &&
                    data.Lookup(L"orphaned_kill_switch_rules").ValueType() == JsonValueType::Array) {
                    orphanedKsRules = data.GetNamedArray(L"orphaned_kill_switch_rules").Size();
                }
                self->DiagnosticsSummaryText().Text(
                    winrt::hstring(::BusterVPN::Localization::FormatConflictSummary(
                        lang,
                        conflicts,
                        svcState,
                        activeKsRules,
                        orphanedKsRules
                    ))
                );
            }

            JsonObject coreObj;
            if (JsonObject::TryParse(ToHString(coresEnv), coreObj) &&
                coreObj.GetNamedBoolean(L"ok", false)) {
                const auto data = coreObj.GetNamedObject(L"data");
                const auto items = data.GetNamedArray(L"items");
                self->lastCoreItems_.clear();
                for (uint32_t i = 0; i < items.Size(); ++i) {
                    const auto item = items.GetObjectAt(i);
                    CoreItemSnapshot snap;
                    snap.name = ToUtf8(item.GetNamedString(L"name", L""));
                    snap.present = item.GetNamedBoolean(L"present", false);
                    snap.hashMatches = item.GetNamedBoolean(L"hash_matches", false);
                    self->lastCoreItems_.push_back(std::move(snap));
                }
                self->RenderCoresStatus();
            }
        };
    }, &MainWindow::coreVerificationInFlight_);
}

void MainWindow::RunFuzzySearch(const std::string& query) {
    RunWorker([seq = ++searchSeq_, query]() {
        const std::string jsonEnv = ::BusterVPN::FfiBridge::FuzzySearchProfilesJson(query);
        return [seq, jsonEnv](MainWindow* self) {
            if (seq != self->searchSeq_) return;
            JsonObject env;
            if (!JsonObject::TryParse(ToHString(jsonEnv), env) ||
                !env.GetNamedBoolean(L"ok", false)) {
                return;
            }
            const auto data = env.GetNamedObject(L"data");
            const auto matches = data.GetNamedArray(L"matches");
            self->filteredProfiles_.clear();
            for (uint32_t i = 0; i < matches.Size(); ++i) {
                const auto m = matches.GetObjectAt(i);
                const auto prof = m.GetNamedObject(L"profile");
                ProfileEntry entry;
                entry.id = ToUtf8(prof.GetNamedString(L"id", L""));
                entry.name = ToUtf8(prof.GetNamedString(L"name", L"Unnamed"));
                entry.protocol = ToUtf8(m.GetNamedString(L"protocol", L""));
                if (m.HasKey(L"country_code") &&
                    m.Lookup(L"country_code").ValueType() == JsonValueType::String) {
                    entry.countryCode = ToUtf8(m.GetNamedString(L"country_code", L""));
                }
                if (prof.HasKey(L"host") && prof.Lookup(L"host").ValueType() == JsonValueType::String) {
                    entry.host = ToUtf8(prof.GetNamedString(L"host", L""));
                }
                entry.port = static_cast<uint16_t>(prof.GetNamedNumber(L"port", 0));
                entry.group = ToUtf8(prof.GetNamedString(L"group", L""));
                entry.isFavorite = prof.GetNamedBoolean(L"is_favorite", false);
                if (prof.HasKey(L"last_latency_ms") &&
                    prof.Lookup(L"last_latency_ms").ValueType() == JsonValueType::Number) {
                    entry.latencyMs = static_cast<int64_t>(prof.GetNamedNumber(L"last_latency_ms", 0));
                }
                self->filteredProfiles_.push_back(std::move(entry));
            }
            self->RenderFilteredProfiles();
        };
    });
}

void MainWindow::RunPingAll() {
    if (pingInFlight_.exchange(true)) {
        return;
    }
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    const bool showInlineStatus = (activeTab_ == ActiveTab::Main);
    if (showInlineStatus) {
        ShowPersistentQuickAnswer(s.pingStartText);
    } else {
        ShowBannerToast(s.pingStartText);
    }
    PingAllButton().IsEnabled(false);

    RunWorker([showInlineStatus]() {
        const std::string envStr = ::BusterVPN::FfiBridge::PingAllProfilesJson();
        return [envStr, showInlineStatus](MainWindow* self) {
            self->PingAllButton().IsEnabled(true);
            const auto& loc = ::BusterVPN::Localization::Strings(self->CurrentLang());
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                self->LoadProfilesAndSettings();
                if (showInlineStatus) {
                    self->ShowTransientQuickAnswer(loc.pingDoneText, 3000);
                }
                self->ShowBannerToast(loc.pingDoneToast);
            } else {
                if (showInlineStatus) {
                    self->ShowTransientQuickAnswer(loc.pingErrorText, 3000);
                }
                self->ShowBannerToast(loc.pingErrorText);
            }
        };
    }, &MainWindow::pingInFlight_, [](MainWindow* self) {
        self->PingAllButton().IsEnabled(true);
        self->ShowBannerToast(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

void MainWindow::RunQuickCommand(const std::string& command) {
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());

    if (command == "status") {
        ShowPersistentQuickAnswer(s.statusQueryingText);
        const auto since = connectedSince_;
        RunWorker([since] {
            ::BusterVPN::PipeClient client;
            const auto res = client.GetStatus();
            return [res, since](MainWindow* self) {
                const auto lang = self->CurrentLang();
                const auto& loc = ::BusterVPN::Localization::Strings(lang);
                if (!res.ok()) {
                    self->QuickAnswerText().Text(loc.serviceUnavailableText);
                    return;
                }
                long long secs = 0;
                if (since.has_value()) {
                    secs = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::steady_clock::now() - *since
                    ).count();
                }
                const auto duration = Counter(RequireServiceResult(res), L"connected_duration_secs", static_cast<double>(secs));
                secs = static_cast<long long>(std::min(duration, 1.0e12));
                const bool en = (lang == ::BusterVPN::AppLang::En);
                const std::wstring summary =
                    (en ? L"Service: Active | Status: " : L"Служба: Активна | Статус: ") +
                    ::BusterVPN::Localization::StatusLabel(lang, self->currentStatus_) +
                    (en ? L" | Profile: " : L" | Профиль: ") +
                    (self->activeProfileName_.empty()
                        ? std::wstring(en ? L"None" : L"Нет")
                        : ::BusterVPN::Utf8ToWide(self->activeProfileName_)) +
                    (en ? L" | Uptime: " : L" | Аптайм: ") +
                    std::to_wstring(secs) + (en ? L"s" : L"с");
                self->QuickAnswerText().Text(winrt::hstring(summary));
            };
        });
        return;
    }

    if (command == "ip") {
        if (!statusKnown_ || (IsTunnelBusy() && !EqualsIgnoreCase(currentStatus_, "connected"))) return;
        const bool connected = EqualsIgnoreCase(currentStatus_, "connected");
        const uint16_t port = connected ? activeHttpPort_ : 0;
        if (connected && port == 0) {
            ShowPersistentQuickAnswer(s.externalIpProxyFailed);
            return;
        }
        ShowPersistentQuickAnswer(s.ipCheckingText);
        const bool maskIp = hideIp_;
        RunWorker([port, maskIp, connected] {
            const std::string envStr = ::BusterVPN::FfiBridge::FetchDiagnosticsJson(port);
            return [envStr, maskIp, connected](MainWindow* self) {
                const auto lang = self->CurrentLang();
                const auto& loc = ::BusterVPN::Localization::Strings(lang);
                JsonObject env;
                if (!JsonObject::TryParse(ToHString(envStr), env) ||
                    !env.GetNamedBoolean(L"ok", false)) {
                    self->QuickAnswerText().Text(connected ? loc.externalIpProxyFailed : loc.ipErrorText);
                    return;
                }
                const auto data = env.GetNamedObject(L"data");
                std::string ip;
                std::string country = "—";
                if (data.HasKey(L"ip_info") &&
                    data.Lookup(L"ip_info").ValueType() == JsonValueType::Object) {
                    const auto info = data.GetNamedObject(L"ip_info");
                    ip = ToUtf8(info.GetNamedString(L"ip", L""));
                    if (!ip.empty() && maskIp) ip = MaskIpAddress(ip);
                    country = ToUtf8(info.GetNamedString(L"country", L"—"));
                }
                if (ip.empty()) {
                    self->QuickAnswerText().Text(connected ? loc.externalIpProxyFailed : loc.ipErrorText);
                    return;
                }
                const auto dns = data.GetNamedObject(L"dns_leak");
                const auto webrtc = data.GetNamedObject(L"webrtc_leak");
                const bool dnsLeak = dns.GetNamedBoolean(L"is_leaking", false);
                const bool rtcLeak = webrtc.GetNamedBoolean(L"is_leaking", false);
                const std::wstring summary =
                    L"IP: " + ::BusterVPN::Utf8ToWide(ip + " (" + country + ")") +
                    L" | " + (dnsLeak ? loc.dnsLeakBadge : loc.dnsOkBadge) +
                    L" | " + (rtcLeak ? loc.webrtcLeakBadge : loc.webrtcOkBadge);
                self->QuickAnswerText().Text(winrt::hstring(summary));
            };
        });
        return;
    }

    if (command == "ping") {
        RunPingAll();
    }
}

void MainWindow::OnSearchTextChanged(IInspectable const&, TextChangedEventArgs const&) {
    const std::string q = TrimLowerAscii(ToUtf8(SearchBox().Text()));
    if (q == "ip" || q == "status" || q == "ping") {
        RunQuickCommand(q);
        return;
    }
    if (quickAnswerHideTimer_) {
        quickAnswerHideTimer_.Stop();
    }
    QuickAnswerCard().Visibility(Visibility::Collapsed);
    RunFuzzySearch(ToUtf8(SearchBox().Text()));
}

void MainWindow::OnServersSearchTextChanged(IInspectable const&, TextChangedEventArgs const&) {
    RunServersTabSearch(ToUtf8(ServersSearchBox().Text()));
}

void MainWindow::RunServersTabSearch(const std::string& query) {
    const uint64_t seq = ++serversSearchSeq_;
    if (TrimLowerAscii(query).empty()) {
        serversSearchActive_ = false;
        serversTabFilteredProfiles_.clear();
        RenderServersPage();
        return;
    }
    RunWorker([query, seq]() {
        const std::string jsonEnv = ::BusterVPN::FfiBridge::FuzzySearchProfilesJson(query);
        return [jsonEnv, seq](MainWindow* self) {
            if (seq != self->serversSearchSeq_.load()) {
                return;
            }
            JsonObject env;
            if (!JsonObject::TryParse(ToHString(jsonEnv), env) ||
                !env.GetNamedBoolean(L"ok", false)) {
                return;
            }
            const auto data = env.GetNamedObject(L"data");
            const auto matches = data.GetNamedArray(L"matches");
            self->serversTabFilteredProfiles_.clear();
            for (uint32_t i = 0; i < matches.Size(); ++i) {
                const auto m = matches.GetObjectAt(i);
                const auto prof = m.GetNamedObject(L"profile");
                ProfileEntry entry;
                entry.id = ToUtf8(prof.GetNamedString(L"id", L""));
                entry.name = ToUtf8(prof.GetNamedString(L"name", L"Unnamed"));
                entry.protocol = ToUtf8(m.GetNamedString(L"protocol", L""));
                if (m.HasKey(L"country_code") &&
                    m.Lookup(L"country_code").ValueType() == JsonValueType::String) {
                    entry.countryCode = ToUtf8(m.GetNamedString(L"country_code", L""));
                }
                if (prof.HasKey(L"host") && prof.Lookup(L"host").ValueType() == JsonValueType::String) {
                    entry.host = ToUtf8(prof.GetNamedString(L"host", L""));
                }
                entry.port = static_cast<uint16_t>(prof.GetNamedNumber(L"port", 0));
                entry.group = ToUtf8(prof.GetNamedString(L"group", L""));
                entry.isFavorite = prof.GetNamedBoolean(L"is_favorite", false);
                if (prof.HasKey(L"last_latency_ms") &&
                    prof.Lookup(L"last_latency_ms").ValueType() == JsonValueType::Number) {
                    entry.latencyMs = static_cast<int64_t>(prof.GetNamedNumber(L"last_latency_ms", 0));
                }
                self->serversTabFilteredProfiles_.push_back(std::move(entry));
            }
            self->serversSearchActive_ = true;
            self->RenderServersPage();
        };
    });
}

void MainWindow::OnSearchResultSelected(IInspectable const&, SelectionChangedEventArgs const&) {
    const int32_t idx = SearchResultsList().SelectedIndex();
    if (idx < 0 || static_cast<size_t>(idx) >= filteredProfiles_.size()) {
        return;
    }
    selectedProfileId_ = filteredProfiles_[static_cast<size_t>(idx)].id;
    UpdateHeroVisualState();
}

void MainWindow::OnSearchResultDoubleTapped(IInspectable const&, DoubleTappedRoutedEventArgs const&) {
    if (!IsTunnelBusy() && !selectedProfileId_.empty()) {
        ConnectProfileId(selectedProfileId_);
    }
}

void MainWindow::OnRootPreviewKeyDown(IInspectable const&, KeyRoutedEventArgs const& args) {
    const auto key = args.Key();
    if (key == VirtualKey::Escape) {
        if (ProcessPickerOverlay().Visibility() == Visibility::Visible) {
            OnCloseProcessPickerClicked(nullptr, nullptr);
            args.Handled(true);
            return;
        }
        if (ImportModalOverlay().Visibility() == Visibility::Visible) {
            OnCloseImportClicked(nullptr, nullptr);
            args.Handled(true);
            return;
        }
        HideToTray();
        args.Handled(true);
        return;
    }

    if (ProcessPickerOverlay().Visibility() == Visibility::Visible ||
        ImportModalOverlay().Visibility() == Visibility::Visible ||
        activeTab_ != ActiveTab::Main) {
        return;
    }

    const uint32_t count = SearchResultsList().Items().Size();
    if (key == VirtualKey::Down && count > 0) {
        int32_t next = SearchResultsList().SelectedIndex() + 1;
        if (next >= static_cast<int32_t>(count)) next = 0;
        SearchResultsList().SelectedIndex(next);
        SearchResultsList().ScrollIntoView(SearchResultsList().SelectedItem());
        args.Handled(true);
        return;
    }

    if (key == VirtualKey::Up && count > 0) {
        int32_t prev = SearchResultsList().SelectedIndex() - 1;
        if (prev < 0) prev = static_cast<int32_t>(count) - 1;
        SearchResultsList().SelectedIndex(prev);
        SearchResultsList().ScrollIntoView(SearchResultsList().SelectedItem());
        args.Handled(true);
        return;
    }

    if (key == VirtualKey::Enter) {
        const std::string q = TrimLowerAscii(ToUtf8(SearchBox().Text()));
        if (q == "ip" || q == "status" || q == "ping") {
            RunQuickCommand(q);
            args.Handled(true);
            return;
        }
        const bool transitioning = EqualsIgnoreCase(currentStatus_, "connecting") ||
                                   EqualsIgnoreCase(currentStatus_, "disconnecting");
        if (!transitioning && !selectedProfileId_.empty()) {
            ConnectProfileId(selectedProfileId_);
            args.Handled(true);
        }
    }
}

void MainWindow::PersistSettingsFromUi() {
    if (lastSettingsJson_.empty()) return;
    JsonObject settingsObj;
    if (!JsonObject::TryParse(ToHString(lastSettingsJson_), settingsObj)) {
        return;
    }
    settingsObj.SetNamedValue(L"auto_update_subscriptions", JsonValue::CreateBooleanValue(autoRefresh_));
    settingsObj.SetNamedValue(L"subscription_update_interval_hours", JsonValue::CreateNumberValue(hours_));
    settingsObj.SetNamedValue(L"adblock_enabled", JsonValue::CreateBooleanValue(AdBlockToggle().IsOn()));
    settingsObj.SetNamedValue(L"dns_preset", JsonValue::CreateStringValue(ToHString(dnsPreset_)));
    settingsObj.SetNamedValue(L"custom_dns_servers", VectorToJsonArray(customDns_));
    settingsObj.SetNamedValue(L"is_tun_enabled", JsonValue::CreateBooleanValue(TunToggle().IsOn()));
    settingsObj.SetNamedValue(L"is_system_proxy_enabled", JsonValue::CreateBooleanValue(ProxyToggle().IsOn()));
    settingsObj.SetNamedValue(L"kill_switch", JsonValue::CreateBooleanValue(KillSwitchToggle().IsOn()));
    settingsObj.SetNamedValue(L"auto_connect_service_boot", JsonValue::CreateBooleanValue(AutoConnectBootToggle().IsOn()));
    settingsObj.SetNamedValue(L"start_with_windows", JsonValue::CreateBooleanValue(AutostartWindowsToggle().IsOn()));
    settingsObj.SetNamedValue(L"minimize_to_tray", JsonValue::CreateBooleanValue(MinimizeToTrayToggle().IsOn()));
    settingsObj.SetNamedValue(L"hide_ip", JsonValue::CreateBooleanValue(hideIp_));
    settingsObj.SetNamedValue(L"language", JsonValue::CreateStringValue(ToHString(activeLanguage_)));
    settingsObj.SetNamedValue(L"accent_theme", JsonValue::CreateStringValue(ToHString(activeThemeId_)));
    settingsObj.SetNamedValue(L"mlp_secret_unlocked", JsonValue::CreateBooleanValue(mlpSecretUnlocked_));
    settingsObj.SetNamedValue(L"mlp_pony_companion_enabled", JsonValue::CreateBooleanValue(mlpPonyCompanionEnabled_));
    settingsObj.SetNamedValue(L"bypass_local_networks", JsonValue::CreateBooleanValue(bypassLan_));
    settingsObj.SetNamedValue(L"bypass_ru", JsonValue::CreateBooleanValue(bypassRu_));
    settingsObj.SetNamedValue(L"block_quic", JsonValue::CreateBooleanValue(blockQuic_));

    JsonObject stObj;
    stObj.SetNamedValue(L"enabled", JsonValue::CreateBooleanValue(splitEnabled_));
    stObj.SetNamedValue(L"mode", JsonValue::CreateStringValue(ToHString(splitMode_)));
    stObj.SetNamedValue(L"apps", VectorToJsonArray(ActiveSplitAppsList()));
    stObj.SetNamedValue(L"bypass_apps", VectorToJsonArray(splitBypassApps_));
    stObj.SetNamedValue(L"proxy_apps", VectorToJsonArray(splitProxyApps_));
    settingsObj.SetNamedValue(L"split_tunneling", stObj);

    JsonArray rulesArr;
    for (const auto& r : routingRules_) {
        JsonObject rObj;
        rObj.SetNamedValue(L"id", JsonValue::CreateStringValue(ToHString(r.id)));
        rObj.SetNamedValue(L"value", JsonValue::CreateStringValue(ToHString(r.value)));
        rObj.SetNamedValue(L"match_type", JsonValue::CreateStringValue(ToHString(r.matchType)));
        rObj.SetNamedValue(L"action", JsonValue::CreateStringValue(ToHString(r.action)));
        rObj.SetNamedValue(L"enabled", JsonValue::CreateBooleanValue(r.enabled));
        rObj.SetNamedValue(L"created_at_utc", JsonValue::CreateStringValue(ToHString(r.createdAtUtc)));
        rulesArr.Append(rObj);
    }
    settingsObj.SetNamedValue(L"routing_rules", rulesArr);

    const std::string updatedJson = ToUtf8(settingsObj.Stringify());
    lastSettingsJson_ = updatedJson;
    savePending_ = true;
    const bool tunnelBusy = IsTunnelBusy() || actionInFlight_.load() || !statusKnown_;
    auto gate = settingsSaveGate_;
    const uint64_t seq = gate->latestSeq.fetch_add(1) + 1;
    auto recover = [seq](MainWindow* self) {
        if (seq != self->settingsSaveGate_->latestSeq.load()) return;
        self->savePending_ = false;
        self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
        self->LoadProfilesAndSettings();
    };
    RunWorker([gate, updatedJson, tunnelBusy, seq]() -> UiTask {
        std::lock_guard<std::mutex> guard(gate->mutex);
        if (seq != gate->latestSeq.load()) return [](MainWindow*) {};
        auto raw = ::BusterVPN::FfiBridge::SaveSettingsJson(updatedJson, tunnelBusy || gate->busy.load());
        return [seq, raw = std::move(raw)](MainWindow* self) {
            if (seq != self->settingsSaveGate_->latestSeq.load()) return;
            self->savePending_ = false;
            const auto response = JsonObject::Parse(ToHString(raw));
            const bool applying = std::exchange(self->applyingDns_, false);
            if (response.GetNamedBoolean(L"ok", false)) {
                if (applying) self->editingDns_ = false;
                self->ClearError();
                self->UpdateRefreshTimer();
                return;
            }
            const auto error = response.GetNamedString(L"error");
            if (applying && self->dnsPreset_ == "Custom") {
                self->DnsError().Text(error);
                self->DnsError().Visibility(Visibility::Visible);
            } else {
                self->ShowError(ToUtf8(error));
            }
            self->LoadProfilesAndSettings();
        };
    }, nullptr, recover);
}

void MainWindow::OnNetworkToggleChanged(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    if (IsTunnelBusy()) {
        ShowErrorW(::BusterVPN::Localization::Strings(CurrentLang()).lockHint);
        LoadProfilesAndSettings();
        return;
    }
    UpdateToggleStatusDots();
    UpdateKillSwitchSplitHint();
    PersistSettingsFromUi();
}

void MainWindow::OnSettingsToggleChanged(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    UpdateToggleStatusDots();
    PersistSettingsFromUi();
}

void MainWindow::OnAutoConnectBootToggled(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    const bool enabled = AutoConnectBootToggle().IsOn();
    PersistSettingsFromUi();
    auto weak = get_weak();
    auto queue = DispatcherQueue();
    std::thread([weak, queue, enabled]() {
        ::BusterVPN::PipeClient client;
        const auto res = client.SetAutoConnectOnBoot(enabled);
        queue.TryEnqueue([weak, res]() {
            if (auto self = weak.get()) {
                if (!res.ok()) {
                    const bool en = (self->CurrentLang() == ::BusterVPN::AppLang::En);
                    self->ShowError((en ? "Failed to update boot auto-connect: " : "Не удалось обновить автоподключение службы: ") + res.errorMessage);
                }
            }
        });
    }).detach();
}

void MainWindow::OnAutostartWindowsToggled(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    const bool enabled = AutostartWindowsToggle().IsOn();
    PersistSettingsFromUi();
    RunMaintenance(enabled ? "enable_autostart" : "disable_autostart", true);
}

void MainWindow::OnLangRuClicked(IInspectable const&, RoutedEventArgs const&) {
    ApplyLanguage("ru");
    PersistSettingsFromUi();
}

void MainWindow::OnLangEnClicked(IInspectable const&, RoutedEventArgs const&) {
    ApplyLanguage("en");
    PersistSettingsFromUi();
}

void MainWindow::ConnectProfileId(const std::string& profileId) {
    if (savePending_ || presetPending_.load() || !statusKnown_ || lastSettingsJson_.empty() ||
        coreVerificationInFlight_.load() || coreUpdateInFlight_.load() || updateInstallInFlight_.load() ||
        EqualsIgnoreCase(currentStatus_, "connecting") || EqualsIgnoreCase(currentStatus_, "disconnecting") ||
        actionInFlight_.exchange(true)) {
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).waitOperation);
        return;
    }
    ClearError();

    const bool shouldDisconnect = EqualsIgnoreCase(currentStatus_, "connected");
    ++smartSeq_;
    ++statusSeq_;
    const bool tunEnabled = TunToggle().IsOn();
    const bool sysProxy = ProxyToggle().IsOn();
    const bool killSwitch = KillSwitchToggle().IsOn();
    const auto lang = CurrentLang();
    // Immediately reflect Connecting/Disconnecting visual motion (orbit arc + ripple) with zero click lag.
    ApplyStatusToUi(shouldDisconnect ? "disconnecting" : "connecting", activeProfileName_);

    RunWorker([shouldDisconnect, profileId, tunEnabled, sysProxy, killSwitch, lang]() {
        std::string errorMsg;
        uint16_t connectedPort = 0;
        bool missingAds = false;
        ::BusterVPN::PipeClient client;

        if (shouldDisconnect) {
            const auto discRes = client.DisconnectTunnel();
            ::BusterVPN::FfiBridge::DisableWinInetProxy();
            if (!discRes.ok()) {
                errorMsg = discRes.errorMessage;
            }
        } else {
            const std::string buildJson = ::BusterVPN::FfiBridge::BuildConnectParamsJson(
                profileId,
                tunEnabled,
                sysProxy,
                killSwitch
            );
            JsonObject buildObj;
            if (!JsonObject::TryParse(ToHString(buildJson), buildObj) ||
                !buildObj.GetNamedBoolean(L"ok", false)) {
                errorMsg = buildObj.HasKey(L"error")
                    ? ToUtf8(buildObj.GetNamedString(L"error", L"Failed to build connect params"))
                    : buildJson;
            } else {
                const auto dataObj = buildObj.GetNamedObject(L"data");
                missingAds = dataObj.GetNamedBoolean(L"adblock_ruleset_missing", false);
                const auto connectParams = dataObj.GetNamedObject(L"connect_params");
                const uint16_t httpPort = static_cast<uint16_t>(dataObj.GetNamedNumber(L"http_port", 0));
                const uint16_t socksPort = static_cast<uint16_t>(dataObj.GetNamedNumber(L"socks_port", 0));

                const auto connRes = client.ConnectTunnel(ToUtf8(connectParams.Stringify()));
                if (!connRes.ok()) {
                    ::BusterVPN::FfiBridge::DisableWinInetProxy();
                    errorMsg = connRes.errorMessage;
                } else {
                    connectedPort = httpPort;
                    if (sysProxy) {
                        const int32_t proxyRc = ::BusterVPN::FfiBridge::EnableWinInetProxy(httpPort, socksPort);
                        if (proxyRc != 0) {
                            client.DisconnectTunnel();
                            ::BusterVPN::FfiBridge::DisableWinInetProxy();
                            connectedPort = 0;
                            errorMsg = ::BusterVPN::WideToUtf8(::BusterVPN::Localization::Strings(lang).wininetRollbackError);
                        }
                    }
                }
            }
        }

        return [missingAds, errorMsg, connectedPort, shouldDisconnect, killSwitch](MainWindow* self) {
            if (missingAds) self->ShowBannerToast(::BusterVPN::Localization::Strings(self->CurrentLang()).missingAds);
            self->activeHttpPort_ = shouldDisconnect ? 0 : connectedPort;
            if (!errorMsg.empty()) {
                self->ShowError(errorMsg);
                if (killSwitch || errorMsg.find("Kill Switch") != std::string::npos) {
                    self->trayAndHotkey_.ShowNotification(
                        ::BusterVPN::Localization::Strings(self->CurrentLang()).connectErrorTitle,
                        ::BusterVPN::Utf8ToWide(errorMsg),
                        true
                    );
                }
            }
            self->PollServiceStatus();
        };
    }, &MainWindow::actionInFlight_, [](MainWindow* self) {
        self->PollServiceStatus();
        self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

void MainWindow::OnConnectClicked(IInspectable const&, RoutedEventArgs const&) {
    std::string targetId = selectedProfileId_;
    if (targetId.empty() && !profiles_.empty()) {
        targetId = profiles_.front().id;
    }
    ConnectProfileId(targetId);
}

void MainWindow::OnSmartConnectClicked(IInspectable const&, RoutedEventArgs const&) {
    if (IsTunnelBusy() || !statusKnown_ || smartPending_.exchange(true)) return;
    RunWorker([seq = ++smartSeq_, generation = loadSeq_] {
        auto result = ::BusterVPN::FfiBridge::SmartConnectProfileJson();
        return [seq, generation, raw = std::move(result)](MainWindow* self) {
            if (self->IsTunnelBusy() || self->smartSeq_ != seq || generation != self->loadSeq_) return;
            JsonObject env;
            if (!JsonObject::TryParse(ToHString(raw), env) || !env.GetNamedBoolean(L"ok", false)) {
                self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).smartConnectNoProfiles);
                return;
            }
            self->selectedProfileId_ = ToUtf8(env.GetNamedObject(L"data").GetNamedString(L"id"));
            self->ConnectProfileId(self->selectedProfileId_);
        };
    }, &MainWindow::smartPending_);
}

void MainWindow::OnPingAllClicked(IInspectable const&, RoutedEventArgs const&) {
    RunPingAll();
}

void MainWindow::OnRefreshAllSubsClicked(IInspectable const&, RoutedEventArgs const&) {
    if (subscriptions_.empty()) {
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).noSubsToast);
        return;
    }
    RefreshSubscriptions(true);
}

void MainWindow::ApplyPreset(const std::string& presetId) {
    if (savePending_ || lastSettingsJson_.empty() || presetPending_.exchange(true)) {
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).waitOperation);
        return;
    }
    activePresetId_ = presetId;
    UpdatePresetButtonStyles(false);
    RunWorker([presetId]() {
        const std::string envStr = ::BusterVPN::FfiBridge::ApplyRoutingPresetJson(presetId);
        return [envStr](MainWindow* self) {
            const auto& loc = ::BusterVPN::Localization::Strings(self->CurrentLang());
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                self->LoadProfilesAndSettings();
                self->ShowTransientQuickAnswer(loc.presetAppliedText, 3000);
            } else {
                self->ShowErrorW(loc.presetErrorText);
            }
        };
    }, &MainWindow::presetPending_);
}

void MainWindow::OnPresetExceptRuClicked(IInspectable const&, RoutedEventArgs const&) {
    ApplyPreset("all_except_ru");
}

void MainWindow::OnPresetAllTrafficClicked(IInspectable const&, RoutedEventArgs const&) {
    ApplyPreset("all_traffic");
}

void MainWindow::OnPresetSelectedClicked(IInspectable const&, RoutedEventArgs const&) {
    ApplyPreset("selected_services");
}

void MainWindow::OnUpdateBannerActionClicked(IInspectable const&, RoutedEventArgs const&) {
    StartUpdateInstallPipeline();
}

void MainWindow::OnDismissUpdateBannerClicked(IInspectable const&, RoutedEventArgs const&) {
    updateBannerDismissed_ = true;
    UpdateBannerCard().Visibility(Visibility::Collapsed);
}

void MainWindow::RenderUpdateUiState() {
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    const bool en = (CurrentLang() == ::BusterVPN::AppLang::En);

    const bool showBanner = !updateBannerDismissed_ &&
                            !availableUpdateVersion_.empty() &&
                            (updateState_ == UpdateState::Available ||
                             updateState_ == UpdateState::ReadyToInstall ||
                             updateState_ == UpdateState::Downloading ||
                             updateState_ == UpdateState::Extracting ||
                             updateState_ == UpdateState::Installing ||
                             updateState_ == UpdateState::Error);
    if (showBanner) {
        UpdateBannerText().Text(winrt::hstring(
            std::wstring(s.updateAvailablePrefix) + ::BusterVPN::Utf8ToWide(availableUpdateVersion_)
        ));
        UpdateBannerActionButton().Content(box_value(preparedRunnerPath_.empty() ? s.downloadUpdateBtn : s.applyUpdateBtn));
        UpdateBannerActionButton().IsEnabled(!updateInstallInFlight_.load() && !updateCheckInFlight_.load());
        UpdateBannerCard().Visibility(Visibility::Visible);
    } else {
        UpdateBannerCard().Visibility(Visibility::Collapsed);
    }

    switch (updateState_) {
    case UpdateState::Idle:
        CheckUpdateButton().IsEnabled(true);
        DownloadUpdateButton().Visibility(Visibility::Collapsed);
        DownloadUpdateButton().IsEnabled(false);
        UpdateStatusText().Text(s.updateDefaultStatus);
        break;
    case UpdateState::Checking:
        CheckUpdateButton().IsEnabled(false);
        DownloadUpdateButton().Visibility(
            availableUpdateVersion_.empty() ? Visibility::Collapsed : Visibility::Visible
        );
        DownloadUpdateButton().IsEnabled(false);
        UpdateStatusText().Text(s.checkingUpdatesStatus);
        break;
    case UpdateState::Available:
        CheckUpdateButton().IsEnabled(true);
        DownloadUpdateButton().Visibility(Visibility::Visible);
        DownloadUpdateButton().IsEnabled(true);
        DownloadUpdateButton().Content(box_value(s.downloadUpdateBtn));
        UpdateStatusText().Text(ToHString(
            (en ? "New version available: v" : "Доступна новая версия: v") + availableUpdateVersion_
        ));
        break;
    case UpdateState::Downloading:
        CheckUpdateButton().IsEnabled(false);
        DownloadUpdateButton().Visibility(Visibility::Visible);
        DownloadUpdateButton().IsEnabled(false);
        DownloadUpdateButton().Content(box_value(s.downloadUpdateBtn));
        UpdateStatusText().Text(s.downloadingUpdateStatus);
        break;
    case UpdateState::Extracting:
        CheckUpdateButton().IsEnabled(false);
        DownloadUpdateButton().Visibility(Visibility::Visible);
        DownloadUpdateButton().IsEnabled(false);
        DownloadUpdateButton().Content(box_value(s.downloadUpdateBtn));
        UpdateStatusText().Text(s.extractingUpdateStatus);
        break;
    case UpdateState::ReadyToInstall:
        CheckUpdateButton().IsEnabled(true);
        DownloadUpdateButton().Visibility(Visibility::Visible);
        DownloadUpdateButton().IsEnabled(true);
        DownloadUpdateButton().Content(box_value(s.applyUpdateBtn));
        UpdateStatusText().Text(ToHString(
            (en ? "Update v" : "Обновление v") + availableUpdateVersion_ +
            (en ? " is verified and ready to install." : " проверено и готово к установке.")
        ));
        break;
    case UpdateState::Installing:
        CheckUpdateButton().IsEnabled(false);
        DownloadUpdateButton().Visibility(Visibility::Visible);
        DownloadUpdateButton().IsEnabled(false);
        DownloadUpdateButton().Content(box_value(s.applyUpdateBtn));
        UpdateStatusText().Text(s.restartingUpdateStatus);
        break;
    case UpdateState::Error:
        CheckUpdateButton().IsEnabled(true);
        if (!availableUpdateVersion_.empty()) {
            DownloadUpdateButton().Visibility(Visibility::Visible);
            DownloadUpdateButton().IsEnabled(true);
            DownloadUpdateButton().Content(box_value(
                !preparedRunnerPath_.empty() ? s.applyUpdateBtn : s.downloadUpdateBtn
            ));
        } else {
            DownloadUpdateButton().Visibility(Visibility::Collapsed);
        }
        if (!lastUpdateError_.empty()) {
            UpdateStatusText().Text(ToHString(lastUpdateError_));
        }
        break;
    }
}

void MainWindow::StartUpdateCheckAsync(bool silentIfErrorOrUpToDate) {
    if (explicitQuitRequested_ || updateInstallInFlight_.load() || updateCheckInFlight_.exchange(true)) {
        return;
    }

    if (!silentIfErrorOrUpToDate) {
        updateState_ = UpdateState::Checking;
        lastUpdateError_.clear();
        RenderUpdateUiState();
    }

    RunWorker([silentIfErrorOrUpToDate]() {
        const std::string envStr = ::BusterVPN::FfiBridge::CheckUpdateJson();
        return [envStr, silentIfErrorOrUpToDate](MainWindow* self) {
            if (self->explicitQuitRequested_ || self->updateInstallInFlight_.load()) {
                return;
            }
            const bool en = (self->CurrentLang() == ::BusterVPN::AppLang::En);
            JsonObject env;
            if (!JsonObject::TryParse(ToHString(envStr), env) ||
                !env.GetNamedBoolean(L"ok", false)) {
                LogUpdateError(envStr);
                if (!silentIfErrorOrUpToDate) {
                    self->lastUpdateError_ = env && env.HasKey(L"error")
                        ? ToUtf8(env.GetNamedString(L"error", L"Update check failed"))
                        : envStr;
                    self->updateState_ = UpdateState::Error;
                    self->RenderUpdateUiState();
                }
                return;
            }

            const auto data = env.GetNamedObject(L"data");
            const bool avail = data.GetNamedBoolean(L"update_available", false);
            const std::string latest = ToUtf8(data.GetNamedString(L"latest_version", ::BusterVPN::AppVersion));
            const std::string notes = (data.HasKey(L"release_notes") &&
                                       data.Lookup(L"release_notes").ValueType() == JsonValueType::String)
                ? ToUtf8(data.GetNamedString(L"release_notes", L""))
                : std::string();

            if (avail) {
                const auto snapshot = ToUtf8(data.Stringify());
                if (self->updateSnapshot_ != snapshot) {
                    self->updateBannerDismissed_ = false;
                    self->updateSnapshot_ = snapshot;
                    self->preparedJobPath_.clear();
                    self->preparedRunnerPath_.clear();
                }
                self->availableUpdateVersion_ = latest;
                self->availableUpdateNotes_ = notes;
                self->lastUpdateError_.clear();
                self->updateState_ = !self->preparedRunnerPath_.empty()
                    ? UpdateState::ReadyToInstall
                    : UpdateState::Available;
                self->RenderUpdateUiState();
            } else {
                self->availableUpdateVersion_.clear();
                self->availableUpdateNotes_.clear();
                self->updateSnapshot_.clear();
                self->preparedJobPath_.clear();
                self->preparedRunnerPath_.clear();
                self->lastUpdateError_.clear();
                self->updateState_ = UpdateState::Idle;
                self->RenderUpdateUiState();
                if (!silentIfErrorOrUpToDate) {
                    const auto installed = ToUtf8(data.GetNamedString(L"current_version", ::BusterVPN::AppVersion));
                    self->UpdateStatusText().Text(ToHString(
                        (en ? "Latest version installed (v" : "Установлена последняя версия (v") + installed + ")"
                    ));
                }
            }
        };
    }, &MainWindow::updateCheckInFlight_, [](MainWindow* self) {
        self->lastUpdateError_ = ::BusterVPN::WideToUtf8(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
        self->updateState_ = UpdateState::Error;
        self->RenderUpdateUiState();
    });
}

void MainWindow::StartUpdateInstallPipeline() {
    const bool en = CurrentLang() == ::BusterVPN::AppLang::En;
    if (explicitQuitRequested_ || updateCheckInFlight_.load() || updateSnapshot_.empty() ||
        updateInstallInFlight_.load()) return;
    if (coreUpdateInFlight_.load() || coreVerificationInFlight_.load() || actionInFlight_.load() || EqualsIgnoreCase(currentStatus_, "disconnecting")) {
        ShowError(en ? "Wait for the current operation to finish." : "Дождитесь завершения текущей операции.");
        return;
    }
    updateInstallInFlight_.store(true);
    lastUpdateError_.clear();
    ClearError();
    updateState_ = preparedRunnerPath_.empty() ? UpdateState::Downloading : UpdateState::Installing;
    RenderUpdateUiState();

    auto weak = get_weak();
    auto queue = DispatcherQueue();
    RunWorker([weak, queue, en, snapshot = updateSnapshot_, runner = preparedRunnerPath_,
                 job = preparedJobPath_, service = preparedHasService_, active = IsTunnelBusy() || serviceKillSwitchActive_]() mutable {
        std::string error;
        bool launched = false;
        try {
            if (runner.empty() || !std::filesystem::is_regular_file(::BusterVPN::Utf8ToWide(runner)) ||
                !std::filesystem::is_regular_file(::BusterVPN::Utf8ToWide(job))) {
                runner.clear();
                job.clear();
                const auto raw = ::BusterVPN::FfiBridge::PrepareNativeUpdateJson(snapshot);
                const auto env = JsonObject::Parse(ToHString(raw));
                if (!env.GetNamedBoolean(L"ok", false)) {
                    throw std::runtime_error(ToUtf8(env.GetNamedString(L"error", L"Update preparation failed")));
                }
                const auto data = env.GetNamedObject(L"data");
                runner = ToUtf8(data.GetNamedString(L"runner_path"));
                job = ToUtf8(data.GetNamedString(L"job_path"));
                service = data.GetNamedBoolean(L"has_service");
            }
            queue.TryEnqueue([weak]() {
                if (auto self = weak.get(); self && !self->explicitQuitRequested_) {
                    self->updateState_ = UpdateState::Installing;
                    self->RenderUpdateUiState();
                }
            });
            DisconnectBeforeUpdate(active, en);
            LaunchNativeUpdate(::BusterVPN::Utf8ToWide(runner), ::BusterVPN::Utf8ToWide(job), service, en);
            launched = true;
        } catch (const winrt::hresult_error& e) {
            error = ToUtf8(e.message());
        } catch (const std::exception& e) {
            error = e.what();
        } catch (...) {
            error = en ? "Unexpected updater error" : "Непредвиденная ошибка обновления";
        }
        if (!launched && error.empty()) error = en ? "Update failed" : "Ошибка обновления";
        if (!launched) LogUpdateError(error);
        return [runner, job, service, error](MainWindow* self) {
            if (error.empty()) {
                self->PerformExplicitQuit(true);
                return;
            }
            self->preparedRunnerPath_ = runner;
            self->preparedJobPath_ = job;
            self->preparedHasService_ = service;
            self->updateState_ = runner.empty() ? UpdateState::Error : UpdateState::ReadyToInstall;
            self->lastUpdateError_ = error;
            self->RenderUpdateUiState();
            self->ShowError(error);
            self->PollServiceStatus();
        };
    }, &MainWindow::updateInstallInFlight_, [](MainWindow* self) {
        self->lastUpdateError_ = ::BusterVPN::WideToUtf8(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
        self->updateState_ = UpdateState::Error;
        self->RenderUpdateUiState();
    });
}

bool MainWindow::StartInTray() {
    if (!trayAndHotkey_.HasTrayIcon()) return false;
    HideToTray();
    return true;
}

void MainWindow::ReadUpdateResult() {
    try {
        const auto local = LocalUpdateData();
        const auto dir = local / L"BusterVPN" / L"logs";
        const auto result = dir / L"last_update_result.json";
        std::ifstream input(result, std::ios::binary);
        if (!input) return;
        const std::string raw((std::istreambuf_iterator<char>(input)), {});
        input.close();
        const auto data = JsonObject::Parse(ToHString(raw));
        const auto status = data.GetNamedString(L"status");
        if (status != L"failed" && status != L"rolled_back") return;
        const bool en = CurrentLang() == ::BusterVPN::AppLang::En;
        std::wstring msg = status == L"rolled_back"
            ? (en ? L"Update rolled back" : L"Обновление отменено, восстановлена предыдущая версия")
            : (en ? L"Update failed" : L"Ошибка обновления");
        msg += L" (" + std::wstring(data.GetNamedString(L"stage", L"?")) + L"). ";
        msg += (dir / L"updater.log").wstring();
        ShowError(::BusterVPN::WideToUtf8(msg));
        trayAndHotkey_.ShowNotification(L"BusterVPN", msg, true);
        std::filesystem::rename(result, dir / L"last_update_result.seen.json");
    } catch (...) {
        LogUpdateError("Could not read or archive last_update_result.json");
    }
}

void MainWindow::OnCheckUpdateClicked(IInspectable const&, RoutedEventArgs const&) {
    StartUpdateCheckAsync(false);
}

void MainWindow::OnDownloadUpdateClicked(IInspectable const&, RoutedEventArgs const&) {
    StartUpdateInstallPipeline();
}

void MainWindow::OnVerifyCoresClicked(IInspectable const&, RoutedEventArgs const&) {
    RefreshServiceAndCoresAsync(true);
}

void MainWindow::OnUpdateCoresClicked(IInspectable const&, RoutedEventArgs const&) {
    if (IsTunnelBusy() || actionInFlight_.load() || updateInstallInFlight_.load() ||
        coreVerificationInFlight_.load() || coreUpdateInFlight_.exchange(true)) {
        ShowError(CurrentLang() == ::BusterVPN::AppLang::En
            ? "Disconnect VPN and wait for other updates to finish."
            : "Отключите VPN и дождитесь завершения других обновлений.");
        return;
    }
    UpdateCoresButton().IsEnabled(false);
    UpdateStatusText().Text(::BusterVPN::Localization::Strings(CurrentLang()).updatingCoresStatus);
    const std::string coresDir = ResolveCoresDirectory();
    RunWorker([coresDir]() {
        std::string envStr;
        try {
            if (CoreServiceIdle()) envStr = ::BusterVPN::FfiBridge::UpdateCoresJson(coresDir);
        } catch (const winrt::hresult_error& e) {
            LogUpdateError(ToUtf8(e.message()));
        } catch (const std::exception& e) {
            LogUpdateError(e.what());
        } catch (...) {
            LogUpdateError("Core update worker failed");
        }
        return [envStr](MainWindow* self) {
            self->UpdateCoresButton().IsEnabled(true);
            self->LoadCapabilities();
            const bool en = (self->CurrentLang() == ::BusterVPN::AppLang::En);
            if (envStr.empty()) {
                const std::string message = en ? "Could not confirm VPN is idle. Core update stopped."
                    : "Не удалось подтвердить, что VPN отключён. Обновление ядер остановлено.";
                self->UpdateStatusText().Text(ToHString(message));
                self->ShowError(message);
                return;
            }
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false)) {
                const auto data = env.GetNamedObject(L"data");
                const std::wstring msg = en
                    ? (data.GetNamedBoolean(L"all_valid", false)
                        ? L"All core binaries and routing databases verified and up to date."
                        : L"Some core binaries or routing databases are missing or failed verification.")
                    : ::BusterVPN::Utf8ToWide(ToUtf8(data.GetNamedString(L"message", L"Ядра проверены и обновлены")));
                self->UpdateStatusText().Text(winrt::hstring(msg));
                self->ShowBannerToast(msg);
                if (data.HasKey(L"items") && data.Lookup(L"items").ValueType() == JsonValueType::Array) {
                    const auto items = data.GetNamedArray(L"items");
                    self->lastCoreItems_.clear();
                    for (uint32_t i = 0; i < items.Size(); ++i) {
                        const auto item = items.GetObjectAt(i);
                        CoreItemSnapshot snap;
                        snap.name = ToUtf8(item.GetNamedString(L"name", L""));
                        snap.present = item.GetNamedBoolean(L"present", false);
                        snap.hashMatches = item.GetNamedBoolean(L"hash_matches", false);
                        self->lastCoreItems_.push_back(std::move(snap));
                    }
                    self->RenderCoresStatus();
                }
            } else {
                const std::string err = env && env.HasKey(L"error")
                    ? ToUtf8(env.GetNamedString(L"error", L"Core update failed"))
                    : envStr;
                self->UpdateStatusText().Text(ToHString(err));
                self->ShowError(err);
            }
        };
    }, &MainWindow::coreUpdateInFlight_, [](MainWindow* self) {
        self->UpdateCoresButton().IsEnabled(true);
        self->UpdateStatusText().Text(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

void MainWindow::OnCheckConflictsClicked(IInspectable const&, RoutedEventArgs const&) {
    const bool active = EqualsIgnoreCase(currentStatus_, "connected");
    auto weak = get_weak();
    auto queue = DispatcherQueue();
    std::thread([weak, queue, active]() {
        const std::string envStr = ::BusterVPN::FfiBridge::CheckConflictsJson(active);
        queue.TryEnqueue([weak, envStr]() {
            if (auto self = weak.get()) {
                const auto lang = self->CurrentLang();
                JsonObject env;
                if (!JsonObject::TryParse(ToHString(envStr), env) ||
                    !env.GetNamedBoolean(L"ok", false)) {
                    self->ShowErrorW(::BusterVPN::Localization::Strings(lang).checkConflictsError);
                    return;
                }
                const auto data = env.GetNamedObject(L"data");
                std::vector<std::string> conflicts;
                if (data.HasKey(L"conflicting_processes") &&
                    data.Lookup(L"conflicting_processes").ValueType() == JsonValueType::Array) {
                    const auto arr = data.GetNamedArray(L"conflicting_processes");
                    for (uint32_t i = 0; i < arr.Size(); ++i) {
                        conflicts.push_back(ToUtf8(arr.GetStringAt(i)));
                    }
                }
                uint32_t activeKsRules = 0;
                if (data.HasKey(L"active_kill_switch_rules") &&
                    data.Lookup(L"active_kill_switch_rules").ValueType() == JsonValueType::Array) {
                    activeKsRules = data.GetNamedArray(L"active_kill_switch_rules").Size();
                }
                uint32_t orphanedKsRules = 0;
                if (data.HasKey(L"orphaned_kill_switch_rules") &&
                    data.Lookup(L"orphaned_kill_switch_rules").ValueType() == JsonValueType::Array) {
                    orphanedKsRules = data.GetNamedArray(L"orphaned_kill_switch_rules").Size();
                }
                const std::string svcState = ToUtf8(data.GetNamedString(L"service_state", L"Unknown"));
                self->DiagnosticsSummaryText().Text(
                    winrt::hstring(::BusterVPN::Localization::FormatConflictSummary(
                        lang,
                        conflicts,
                        svcState,
                        activeKsRules,
                        orphanedKsRules
                    ))
                );
            }
        });
    }).detach();
}

void MainWindow::RunServiceActionWithElevation(const std::string& serviceVerb) {
    auto weak = get_weak();
    auto queue = DispatcherQueue();
    const auto lang = CurrentLang();
    std::thread([weak, queue, serviceVerb, lang]() {
        const std::string directAction = serviceVerb + "_service";
        const std::string envStr = ::BusterVPN::FfiBridge::MaintenanceActionJson(directAction);
        JsonObject env;
        const bool directOk = JsonObject::TryParse(ToHString(envStr), env) &&
                              env.GetNamedBoolean(L"ok", false);
        if (directOk) {
            const std::wstring okMsg = (lang == ::BusterVPN::AppLang::En)
                ? (L"BusterVPNService: " + ::BusterVPN::Utf8ToWide(serviceVerb) + L" completed.")
                : ::BusterVPN::Utf8ToWide(ToUtf8(env.GetNamedObject(L"data").GetNamedString(L"message", L"Готово")));
            queue.TryEnqueue([weak, okMsg]() {
                if (auto self = weak.get()) {
                    self->ClearError();
                    self->DiagnosticsSummaryText().Text(winrt::hstring(okMsg));
                    self->ShowBannerToast(okMsg);
                    self->RefreshServiceAndCoresAsync();
                    self->PollServiceStatus();
                }
            });
            return;
        }

        const std::string errStr = env.HasKey(L"error")
            ? ToUtf8(env.GetNamedString(L"error", L""))
            : envStr;

        // If non-elevated user got Access Denied, elevate `busterctl.exe service <verb>` via UAC.
        if (ContainsAccessDeniedHint(errStr)) {
            const std::wstring ctlExe = ResolveBusterCtlExe();
            if (ctlExe.empty()) {
                queue.TryEnqueue([weak]() {
                    if (auto self = weak.get()) {
                        self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).busterctlNotFoundMsg);
                    }
                });
                return;
            }

            const std::wstring params = L"service " + ::BusterVPN::Utf8ToWide(serviceVerb);
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb = L"runas";
            sei.lpFile = ctlExe.c_str();
            sei.lpParameters = params.c_str();
            sei.nShow = SW_HIDE;

            if (!ShellExecuteExW(&sei)) {
                const DWORD gle = GetLastError();
                queue.TryEnqueue([weak, gle]() {
                    if (auto self = weak.get()) {
                        const auto& loc = ::BusterVPN::Localization::Strings(self->CurrentLang());
                        if (gle == ERROR_CANCELLED) {
                            self->ShowBannerToast(loc.uacCancelledMsg);
                        } else {
                            self->ShowErrorW(
                                (self->CurrentLang() == ::BusterVPN::AppLang::En)
                                    ? L"Administrator privileges are required to manage BusterVPNService."
                                    : L"Требуются права администратора для управления службой BusterVPNService."
                            );
                        }
                    }
                });
                return;
            }

            DWORD exitCode = 0;
            if (sei.hProcess != nullptr) {
                WaitForSingleObject(sei.hProcess, 15000);
                GetExitCodeProcess(sei.hProcess, &exitCode);
                CloseHandle(sei.hProcess);
            }

            queue.TryEnqueue([weak, exitCode, serviceVerb]() {
                if (auto self = weak.get()) {
                    const bool en = (self->CurrentLang() == ::BusterVPN::AppLang::En);
                    if (exitCode == 0) {
                        const std::wstring msg = en
                            ? (L"BusterVPNService: " + ::BusterVPN::Utf8ToWide(serviceVerb) + L" succeeded.")
                            : L"Команда управления службой BusterVPNService выполнена.";
                        self->ClearError();
                        self->DiagnosticsSummaryText().Text(winrt::hstring(msg));
                        self->ShowBannerToast(msg);
                    } else {
                        self->ShowErrorW(en
                            ? L"Elevated service action returned an error. Check logs."
                            : L"Не удалось выполнить действие со службой BusterVPNService.");
                    }
                    self->RefreshServiceAndCoresAsync();
                    self->PollServiceStatus();
                }
            });
            return;
        }

        queue.TryEnqueue([weak, errStr]() {
            if (auto self = weak.get()) {
                self->ShowError(errStr);
            }
        });
    }).detach();
}

void MainWindow::RunMaintenance(const std::string& action, bool notifyBanner) {
    auto weak = get_weak();
    auto queue = DispatcherQueue();
    std::thread([weak, queue, action, notifyBanner]() {
        const std::string envStr = ::BusterVPN::FfiBridge::MaintenanceActionJson(action);
        queue.TryEnqueue([weak, envStr, notifyBanner]() {
            if (auto self = weak.get()) {
                JsonObject env;
                if (JsonObject::TryParse(ToHString(envStr), env) &&
                    env.GetNamedBoolean(L"ok", false)) {
                    const std::string msg = ToUtf8(env.GetNamedObject(L"data").GetNamedString(L"message", L"Done"));
                    self->ClearError();
                    self->DiagnosticsSummaryText().Text(ToHString(msg));
                    if (notifyBanner) {
                        self->ShowBannerToast(::BusterVPN::Utf8ToWide(msg));
                    }
                    self->RefreshServiceAndCoresAsync();
                } else {
                    const std::string err = env.HasKey(L"error")
                        ? ToUtf8(env.GetNamedString(L"error", L"Operation failed"))
                        : envStr;
                    if (ContainsAccessDeniedHint(err)) {
                        self->ShowErrorW(
                            (self->CurrentLang() == ::BusterVPN::AppLang::En)
                                ? L"Administrator privileges are required for this operation."
                                : L"Для выполнения этой операции требуются права администратора."
                        );
                    } else {
                        self->ShowError(err);
                    }
                }
            }
        });
    }).detach();
}

void MainWindow::OnInstallServiceClicked(IInspectable const&, RoutedEventArgs const&) {
    RunServiceActionWithElevation("install");
}

void MainWindow::OnStartServiceClicked(IInspectable const&, RoutedEventArgs const&) {
    RunServiceActionWithElevation("start");
}

void MainWindow::OnRestartServiceClicked(IInspectable const&, RoutedEventArgs const&) {
    RunServiceActionWithElevation("restart");
}

void MainWindow::OnFlushDnsClicked(IInspectable const&, RoutedEventArgs const&) {
    RunMaintenance("flush_dns_wininet", true);
}

void MainWindow::OnCleanKillSwitchClicked(IInspectable const&, RoutedEventArgs const&) {
    RunMaintenance("clean_killswitch_rules", true);
}

void MainWindow::PerformExplicitQuit(bool forUpdate) {
    if (explicitQuitRequested_ || (!forUpdate && updateInstallInFlight_.load())) {
        return;
    }
    explicitQuitRequested_ = true;
    if (subscriptionTimer_) subscriptionTimer_.Stop();
    if (statusTimer_) statusTimer_.Stop();
    if (easterEggResetTimer_) easterEggResetTimer_.Stop();
    if (toastHideTimer_) toastHideTimer_.Stop();
    if (quickAnswerHideTimer_) quickAnswerHideTimer_.Stop();
    if (resizeDebounceTimer_) resizeDebounceTimer_.Stop();
    if (sessionTimer_) sessionTimer_.Stop();
    if (ipRefreshTimer_) ipRefreshTimer_.Stop();
    if (startupUpdateTimer_) startupUpdateTimer_.Stop();
    StopRepeatingAnimations();
    ponyCompanion_.Detach();
    if (auto* guard = App::GetSingleInstanceGuard()) {
        guard->StopActivationListener();
    }
    HideToTray();
    // A window which has never had a tunnel or kill switch has no session to tear down.
    // Avoid changing system proxy settings and invalidating another client's service session.
    if (forUpdate || (statusKnown_ && !sessionObserved_ && !actionInFlight_.load() &&
        EqualsIgnoreCase(currentStatus_, "disconnected"))) {
        backdropHelper_.Detach();
        trayAndHotkey_.Shutdown();
        Application::Current().Exit();
        return;
    }

    auto weak = get_weak();
    auto queue = DispatcherQueue();
    std::thread([weak, queue]() {
        ::BusterVPN::PipeClient client;
        client.DisconnectTunnel();
        ::BusterVPN::FfiBridge::DisableWinInetProxy();
        queue.TryEnqueue([weak]() {
            if (auto self = weak.get()) {
                self->backdropHelper_.Detach();
                self->trayAndHotkey_.Shutdown();
            }
            Application::Current().Exit();
        });
    }).detach();
}

void MainWindow::OnExplicitQuitClicked(IInspectable const&, RoutedEventArgs const&) {
    PerformExplicitQuit();
}

bool MainWindow::IsActiveThemeLight() const {
    return ::BusterVPN::ThemeManager::FindTheme(activeThemeId_).isLight;
}

std::vector<std::string>& MainWindow::ActiveSplitAppsList() {
    return (splitMode_ == "proxy_selected") ? splitProxyApps_ : splitBypassApps_;
}

const std::vector<std::string>& MainWindow::ActiveSplitAppsList() const {
    return (splitMode_ == "proxy_selected") ? splitProxyApps_ : splitBypassApps_;
}

void MainWindow::UpdateSplitModeButtons() {
    const auto primaryStyle = ThemeStyle(L"BusterPrimaryButtonStyle");
    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    const bool isProxy = (splitMode_ == "proxy_selected");
    SplitModeBypassButton().Style(!isProxy ? primaryStyle : secondaryStyle);
    SplitModeProxyButton().Style(isProxy ? primaryStyle : secondaryStyle);
}

void MainWindow::UpdateRuleActionButtons() {
    const auto primaryStyle = ThemeStyle(L"BusterPrimaryButtonStyle");
    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    RuleActionDirectBtn().Style(EqualsIgnoreCase(newRuleAction_, "direct") ? primaryStyle : secondaryStyle);
    RuleActionProxyBtn().Style(EqualsIgnoreCase(newRuleAction_, "proxy") ? primaryStyle : secondaryStyle);
    RuleActionBlockBtn().Style(EqualsIgnoreCase(newRuleAction_, "block") ? primaryStyle : secondaryStyle);
}

void MainWindow::RenderRoutingTab() {
    routingViewDirty_ = false;
    UpdateSplitModeButtons();
    UpdateRuleActionButtons();
    RenderSplitPresetsGrid();
    RenderSplitActiveApps();
    RenderCustomRulesList();
    RoutingReconnectBanner().Visibility(IsTunnelBusy() ? Visibility::Visible : Visibility::Collapsed);
}

void MainWindow::RenderSplitPresetsGrid() {
    auto grid = SplitPresetsGrid();
    if (!grid) return;

    grid.Children().Clear();
    grid.ColumnDefinitions().Clear();
    grid.RowDefinitions().Clear();

    constexpr int cols = 4;
    constexpr size_t presetCount = std::size(kSplitAppPresets);
    const int rows = static_cast<int>((presetCount + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
    for (int c = 0; c < cols; ++c) {
        ColumnDefinition cd;
        cd.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        grid.ColumnDefinitions().Append(cd);
    }
    for (int r = 0; r < rows; ++r) {
        RowDefinition rd;
        rd.Height(GridLengthHelper::Auto());
        grid.RowDefinitions().Append(rd);
    }

    const auto& activeList = ActiveSplitAppsList();
    const bool isLight = IsActiveThemeLight();
    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    auto weak = get_weak();

    for (size_t i = 0; i < presetCount; ++i) {
        const auto& preset = kSplitAppPresets[i];
        const std::string exe = preset.exeName;
        const bool selected = std::find(activeList.begin(), activeList.end(), exe) != activeList.end();

        Button chip;
        chip.Style(secondaryStyle);
        chip.HorizontalAlignment(HorizontalAlignment::Stretch);
        chip.HorizontalContentAlignment(HorizontalAlignment::Left);
        chip.Padding(ThicknessHelper::FromLengths(9, 6, 9, 6));
        chip.CornerRadius(CornerRadiusHelper::FromUniformRadius(12));
        chip.BorderBrush(selected
            ? ThemeBrush(L"BusterAccentBrush")
            : ThemeBrush(L"BusterSubtleBorderBrush"));
        chip.BorderThickness(ThicknessHelper::FromUniformLength(selected ? 2.0 : 1.0));
        chip.UseLayoutRounding(true);

        StackPanel content;
        content.Orientation(Orientation::Horizontal);
        content.Spacing(6);
        content.VerticalAlignment(VerticalAlignment::Center);

        const auto iconDesc = ::BusterVPN::AppIconHelper::ResolveProcessIcon(exe);
        content.Children().Append(
            ::BusterVPN::AppIconHelper::CreateIconElement(iconDesc, isLight, 15.0, true)
        );

        TextBlock txt;
        txt.Text(winrt::hstring(preset.label));
        txt.FontFamily(bodyFont_);
        txt.FontWeight(Windows::UI::Text::FontWeights::Normal());
        txt.FontSize(10.5);
        txt.TextTrimming(TextTrimming::CharacterEllipsis);
        txt.VerticalAlignment(VerticalAlignment::Center);
        txt.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        content.Children().Append(txt);

        chip.Content(content);
        chip.Click([weak, exe, selected](auto const&, auto const&) {
            if (auto self = weak.get()) {
                if (selected) {
                    self->RemoveSplitTunnelApp(exe);
                } else {
                    self->AddSplitTunnelApp(exe, false);
                }
            }
        });

        Grid::SetRow(chip, static_cast<int>(i / static_cast<size_t>(cols)));
        Grid::SetColumn(chip, static_cast<int>(i % static_cast<size_t>(cols)));
        grid.Children().Append(chip);
    }
}

void MainWindow::RenderSplitActiveApps() {
    auto grid = SplitActiveAppsGrid();
    if (!grid) return;

    grid.Children().Clear();
    grid.ColumnDefinitions().Clear();
    grid.RowDefinitions().Clear();

    const auto& apps = ActiveSplitAppsList();
    if (apps.empty()) {
        SplitEmptyAppsText().Visibility(Visibility::Visible);
        grid.Visibility(Visibility::Collapsed);
        return;
    }

    SplitEmptyAppsText().Visibility(Visibility::Collapsed);
    grid.Visibility(Visibility::Visible);

    constexpr int cols = 2;
    const int rows = static_cast<int>((apps.size() + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
    for (int c = 0; c < cols; ++c) {
        ColumnDefinition cd;
        cd.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        grid.ColumnDefinitions().Append(cd);
    }
    for (int r = 0; r < rows; ++r) {
        RowDefinition rd;
        rd.Height(GridLengthHelper::Auto());
        grid.RowDefinitions().Append(rd);
    }

    const bool isLight = IsActiveThemeLight();
    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    auto weak = get_weak();

    for (size_t i = 0; i < apps.size(); ++i) {
        const std::string exe = apps[i];
        const auto iconDesc = ::BusterVPN::AppIconHelper::ResolveProcessIcon(exe);

        Border chip;
        chip.Padding(ThicknessHelper::FromLengths(9, 6, 6, 6));
        chip.CornerRadius(CornerRadiusHelper::FromUniformRadius(12));
        chip.Background(ThemeBrush(L"BusterCardAltBrush"));
        chip.BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
        chip.BorderThickness(ThicknessHelper::FromUniformLength(1.0));
        chip.BackgroundSizing(BackgroundSizing::OuterBorderEdge);
        chip.UseLayoutRounding(true);

        Grid row;
        row.ColumnSpacing(7);
        ColumnDefinition iconCol;
        iconCol.Width(GridLengthHelper::Auto());
        ColumnDefinition nameCol;
        nameCol.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        ColumnDefinition delCol;
        delCol.Width(GridLengthHelper::Auto());
        row.ColumnDefinitions().Append(iconCol);
        row.ColumnDefinitions().Append(nameCol);
        row.ColumnDefinitions().Append(delCol);

        auto iconEl = ::BusterVPN::AppIconHelper::CreateIconElement(iconDesc, isLight, 15.0, true);
        Grid::SetColumn(iconEl.as<FrameworkElement>(), 0);
        row.Children().Append(iconEl);

        TextBlock nameTxt;
        nameTxt.Text(ToHString(exe));
        nameTxt.FontFamily(bodyFont_);
        nameTxt.FontSize(11.0);
        nameTxt.TextTrimming(TextTrimming::CharacterEllipsis);
        nameTxt.VerticalAlignment(VerticalAlignment::Center);
        nameTxt.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        Grid::SetColumn(nameTxt, 1);
        row.Children().Append(nameTxt);

        Button rmBtn;
        rmBtn.Style(secondaryStyle);
        rmBtn.Padding(ThicknessHelper::FromLengths(6, 2, 6, 2));
        rmBtn.CornerRadius(CornerRadiusHelper::FromUniformRadius(6));
        rmBtn.FontSize(11.0);
        rmBtn.Foreground(ThemeBrush(L"BusterRoseBrush"));
        rmBtn.Content(box_value(L"×"));
        rmBtn.Click([weak, exe](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->RemoveSplitTunnelApp(exe);
            }
        });
        Grid::SetColumn(rmBtn, 2);
        row.Children().Append(rmBtn);

        chip.Child(row);
        Grid::SetRow(chip, static_cast<int>(i / static_cast<size_t>(cols)));
        Grid::SetColumn(chip, static_cast<int>(i % static_cast<size_t>(cols)));
        grid.Children().Append(chip);
    }
}

void MainWindow::RenderCustomRulesList() {
    auto panel = CustomRulesListPanel();
    if (!panel) return;
    panel.Children().Clear();

    if (routingRules_.empty()) {
        CustomRulesEmptyText().Visibility(Visibility::Visible);
        return;
    }
    CustomRulesEmptyText().Visibility(Visibility::Collapsed);

    const bool isLight = IsActiveThemeLight();
    const auto& s = ::BusterVPN::Localization::Strings(CurrentLang());
    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    auto weak = get_weak();

    for (const auto& rule : routingRules_) {
        Border card;
        card.Padding(ThicknessHelper::FromLengths(10, 7, 8, 7));
        card.CornerRadius(CornerRadiusHelper::FromUniformRadius(12));
        card.Background(ThemeBrush(L"BusterCardAltBrush"));
        card.BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
        card.BorderThickness(ThicknessHelper::FromUniformLength(1.0));
        card.BackgroundSizing(BackgroundSizing::OuterBorderEdge);
        card.UseLayoutRounding(true);

        Grid row;
        row.ColumnSpacing(8);
        ColumnDefinition iconCol;
        iconCol.Width(GridLengthHelper::Auto());
        ColumnDefinition valCol;
        valCol.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        ColumnDefinition actionCol;
        actionCol.Width(GridLengthHelper::Auto());
        ColumnDefinition delCol;
        delCol.Width(GridLengthHelper::Auto());
        row.ColumnDefinitions().Append(iconCol);
        row.ColumnDefinitions().Append(valCol);
        row.ColumnDefinitions().Append(actionCol);
        row.ColumnDefinitions().Append(delCol);

        const auto svcIcon = ::BusterVPN::AppIconHelper::ResolveServiceIcon(rule.value);
        if (svcIcon.has_value()) {
            auto iconEl = ::BusterVPN::AppIconHelper::CreateIconElement(*svcIcon, isLight, 15.0, true);
            Grid::SetColumn(iconEl.as<FrameworkElement>(), 0);
            row.Children().Append(iconEl);
        } else {
            FontIcon fi;
            fi.Glyph(rule.matchType == "ipCidr" ? L"\uE968" : L"\uE774");
            fi.FontSize(13.0);
            fi.VerticalAlignment(VerticalAlignment::Center);
            fi.Foreground(ThemeBrush(L"BusterTextMutedBrush"));
            Grid::SetColumn(fi, 0);
            row.Children().Append(fi);
        }

        StackPanel meta;
        meta.VerticalAlignment(VerticalAlignment::Center);
        TextBlock valTxt;
        valTxt.Text(ToHString(rule.value));
        valTxt.FontFamily(bodyMediumFont_);
        valTxt.FontSize(11.5);
        valTxt.TextTrimming(TextTrimming::CharacterEllipsis);
        valTxt.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        meta.Children().Append(valTxt);
        Grid::SetColumn(meta, 1);
        row.Children().Append(meta);

        Border actionPill;
        actionPill.Padding(ThicknessHelper::FromLengths(8, 3, 8, 3));
        actionPill.CornerRadius(CornerRadiusHelper::FromUniformRadius(10));
        actionPill.Background(ThemeBrush(L"BusterCardBrush"));
        actionPill.BorderBrush(ThemeBrush(L"BusterSubtleBorderBrush"));
        actionPill.BorderThickness(ThicknessHelper::FromUniformLength(1.0));
        actionPill.BackgroundSizing(BackgroundSizing::OuterBorderEdge);
        actionPill.UseLayoutRounding(true);
        actionPill.VerticalAlignment(VerticalAlignment::Center);

        TextBlock actionTxt;
        actionTxt.FontFamily(bodySemiBoldFont_);
        actionTxt.FontWeight(Windows::UI::Text::FontWeights::Normal());
        actionTxt.FontSize(11.0);
        if (EqualsIgnoreCase(rule.action, "direct")) {
            actionTxt.Text(s.ruleActionDirect);
            actionTxt.Foreground(ThemeBrush(L"BusterEmeraldBrush"));
        } else if (EqualsIgnoreCase(rule.action, "block")) {
            actionTxt.Text(s.ruleActionBlock);
            actionTxt.Foreground(ThemeBrush(L"BusterRoseBrush"));
        } else {
            actionTxt.Text(s.ruleActionProxy);
            actionTxt.Foreground(ThemeBrush(L"BusterAccentBrush"));
        }
        actionPill.Child(actionTxt);
        Grid::SetColumn(actionPill, 2);
        row.Children().Append(actionPill);

        const std::string ruleId = rule.id;
        Button delBtn;
        delBtn.Style(secondaryStyle);
        delBtn.Padding(ThicknessHelper::FromLengths(8, 3, 8, 3));
        delBtn.CornerRadius(CornerRadiusHelper::FromUniformRadius(7));
        delBtn.FontSize(12.0);
        delBtn.Foreground(ThemeBrush(L"BusterRoseBrush"));
        delBtn.Content(box_value(L"×"));
        delBtn.Click([weak, ruleId](auto const&, auto const&) {
            if (auto self = weak.get()) {
                auto& rules = self->routingRules_;
                rules.erase(
                    std::remove_if(rules.begin(), rules.end(), [&](const RoutingRuleEntry& e) {
                        return e.id == ruleId;
                    }),
                    rules.end()
                );
                self->RenderCustomRulesList();
                self->PersistSettingsFromUi();
            }
        });
        Grid::SetColumn(delBtn, 3);
        row.Children().Append(delBtn);

        card.Child(row);
        panel.Children().Append(card);
    }
}

void MainWindow::AddSplitTunnelApp(const std::string& exeName, bool showToast) {
    const std::string normalized = NormalizeExeName(exeName);
    if (normalized.empty()) {
        return;
    }
    auto& list = ActiveSplitAppsList();
    if (std::find(list.begin(), list.end(), normalized) != list.end()) {
        if (showToast) {
            ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).processAlreadyAddedToast);
        }
        return;
    }
    list.push_back(normalized);
    if (!splitEnabled_) {
        splitEnabled_ = true;
        suppressToggleEvents_ = true;
        SplitTunnelEnabledToggle().IsOn(true);
        suppressToggleEvents_ = false;
    }
    RenderSplitPresetsGrid();
    RenderSplitActiveApps();
    PersistSettingsFromUi();
    if (showToast) {
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).processAddedToast);
    }
}

void MainWindow::RemoveSplitTunnelApp(const std::string& exeName) {
    const std::string normalized = NormalizeExeName(exeName);
    auto& list = ActiveSplitAppsList();
    list.erase(std::remove(list.begin(), list.end(), normalized), list.end());
    RenderSplitPresetsGrid();
    RenderSplitActiveApps();
    PersistSettingsFromUi();
}

void MainWindow::OnSplitTunnelToggleChanged(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    splitEnabled_ = SplitTunnelEnabledToggle().IsOn();
    UpdateKillSwitchSplitHint();
    RenderExternalIpBar();
    PersistSettingsFromUi();
}

void MainWindow::OnSplitModeBypassClicked(IInspectable const&, RoutedEventArgs const&) {
    if (splitMode_ == "bypass_selected") return;
    splitMode_ = "bypass_selected";
    RenderRoutingTab();
    UpdateKillSwitchSplitHint();
    RenderExternalIpBar();
    PersistSettingsFromUi();
}

void MainWindow::OnSplitModeProxyClicked(IInspectable const&, RoutedEventArgs const&) {
    if (splitMode_ == "proxy_selected") return;
    splitMode_ = "proxy_selected";
    RenderRoutingTab();
    UpdateKillSwitchSplitHint();
    RenderExternalIpBar();
    PersistSettingsFromUi();
}

void MainWindow::OnAddManualExeClicked(IInspectable const&, RoutedEventArgs const&) {
    const std::string raw = ToUtf8(ManualExeInput().Text());
    const std::string normalized = NormalizeExeName(raw);
    if (normalized.empty()) {
        return;
    }
    ManualExeInput().Text(L"");
    AddSplitTunnelApp(normalized, true);
}

void MainWindow::OnBrowseExeClicked(IInspectable const&, RoutedEventArgs const&) {
    wchar_t fileBuf[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Executables (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        const std::string fullUtf8 = ::BusterVPN::WideToUtf8(std::wstring_view(fileBuf));
        AddSplitTunnelApp(fullUtf8, true);
    }
}

void MainWindow::LoadRunningProcessesAsync() {
    if (processesLoading_.exchange(true)) {
        return;
    }
    ProcessPickerStatusText().Text(::BusterVPN::Localization::Strings(CurrentLang()).processPickerLoadingText);
    ProcessPickerStatusText().Visibility(Visibility::Visible);
    ProcessPickerListPanel().Children().Clear();

    RunWorker([]() {
        const std::string envStr = ::BusterVPN::FfiBridge::ListRunningProcessesJson();
        return [envStr](MainWindow* self) {
            self->runningProcesses_.clear();
            JsonObject env;
            if (JsonObject::TryParse(ToHString(envStr), env) &&
                env.GetNamedBoolean(L"ok", false) &&
                env.HasKey(L"data") &&
                env.Lookup(L"data").ValueType() == JsonValueType::Array) {
                const auto arr = env.GetNamedArray(L"data");
                for (uint32_t i = 0; i < arr.Size(); ++i) {
                    if (arr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    const auto obj = arr.GetObjectAt(i);
                    RunningProcessEntry p;
                    p.name = SafeJsonString(obj, L"name");
                    p.exeName = SafeJsonString(obj, L"exe_name");
                    p.path = SafeJsonString(obj, L"path");
                    if (!p.exeName.empty()) {
                        self->runningProcesses_.push_back(std::move(p));
                    }
                }
            }
            self->RenderProcessPickerList();
        };
    }, &MainWindow::processesLoading_, [](MainWindow* self) {
        self->ProcessPickerStatusText().Text(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

void MainWindow::RenderProcessPickerList() {
    auto panel = ProcessPickerListPanel();
    if (!panel) return;
    panel.Children().Clear();

    const std::string query = TrimLowerAscii(ToUtf8(ProcessPickerSearchInput().Text()));
    const bool isLight = IsActiveThemeLight();
    const auto secondaryStyle = ThemeStyle(L"BusterSecondaryButtonStyle");
    const auto& activeApps = ActiveSplitAppsList();
    auto weak = get_weak();

    size_t shown = 0;
    for (const auto& proc : runningProcesses_) {
        if (!query.empty()) {
            const std::string lowName = TrimLowerAscii(proc.name);
            const std::string lowExe = TrimLowerAscii(proc.exeName);
            if (lowName.find(query) == std::string::npos &&
                lowExe.find(query) == std::string::npos) {
                continue;
            }
        }
        ++shown;

        const std::string normExe = NormalizeExeName(proc.exeName);
        const bool alreadyAdded = std::find(activeApps.begin(), activeApps.end(), normExe) != activeApps.end();
        const auto iconDesc = ::BusterVPN::AppIconHelper::ResolveProcessIcon(proc.exeName, proc.path);

        Button itemBtn;
        itemBtn.Style(secondaryStyle);
        itemBtn.HorizontalAlignment(HorizontalAlignment::Stretch);
        itemBtn.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        itemBtn.Padding(ThicknessHelper::FromLengths(10, 7, 10, 7));
        itemBtn.CornerRadius(CornerRadiusHelper::FromUniformRadius(9));

        Grid row;
        row.ColumnSpacing(9);
        ColumnDefinition iconCol;
        iconCol.Width(GridLengthHelper::Auto());
        ColumnDefinition infoCol;
        infoCol.Width(GridLengthHelper::FromValueAndType(1.0, GridUnitType::Star));
        ColumnDefinition stateCol;
        stateCol.Width(GridLengthHelper::Auto());
        row.ColumnDefinitions().Append(iconCol);
        row.ColumnDefinitions().Append(infoCol);
        row.ColumnDefinitions().Append(stateCol);

        auto iconEl = ::BusterVPN::AppIconHelper::CreateIconElement(iconDesc, isLight, 16.0, true);
        Grid::SetColumn(iconEl.as<FrameworkElement>(), 0);
        row.Children().Append(iconEl);

        StackPanel meta;
        meta.VerticalAlignment(VerticalAlignment::Center);
        TextBlock titleTxt;
        titleTxt.Text(ToHString(proc.name.empty() ? proc.exeName : proc.name));
        titleTxt.FontFamily(bodyMediumFont_);
        titleTxt.FontWeight(Windows::UI::Text::FontWeights::Normal());
        titleTxt.FontSize(12.5);
        titleTxt.TextTrimming(TextTrimming::CharacterEllipsis);
        titleTxt.Foreground(ThemeBrush(L"BusterTextPrimaryBrush"));
        meta.Children().Append(titleTxt);

        TextBlock exeTxt;
        exeTxt.Text(ToHString(proc.exeName));
        exeTxt.FontFamily(bodyLightFont_);
        exeTxt.FontSize(10.5);
        exeTxt.TextTrimming(TextTrimming::CharacterEllipsis);
        exeTxt.Foreground(ThemeBrush(L"BusterTextMutedBrush"));
        meta.Children().Append(exeTxt);
        Grid::SetColumn(meta, 1);
        row.Children().Append(meta);

        TextBlock stateTxt;
        stateTxt.Text(alreadyAdded ? L"✓" : L"+");
        stateTxt.FontFamily(bodySemiBoldFont_);
        stateTxt.FontSize(13.0);
        stateTxt.VerticalAlignment(VerticalAlignment::Center);
        stateTxt.Foreground(ThemeBrush(alreadyAdded ? L"BusterEmeraldBrush" : L"BusterAccentBrush"));
        Grid::SetColumn(stateTxt, 2);
        row.Children().Append(stateTxt);

        itemBtn.Content(row);
        itemBtn.Click([weak, normExe](auto const&, auto const&) {
            if (auto self = weak.get()) {
                self->AddSplitTunnelApp(normExe, true);
                self->RenderProcessPickerList();
            }
        });
        panel.Children().Append(itemBtn);
    }

    if (shown == 0) {
        ProcessPickerStatusText().Text(::BusterVPN::Localization::Strings(CurrentLang()).processPickerEmptyText);
        ProcessPickerStatusText().Visibility(Visibility::Visible);
    } else {
        ProcessPickerStatusText().Visibility(Visibility::Collapsed);
    }
}

void MainWindow::OnOpenProcessPickerClicked(IInspectable const&, RoutedEventArgs const&) {
    ProcessPickerSearchInput().Text(L"");
    ::BusterVPN::MotionHelper::ShowModalAnimated(ProcessPickerOverlay(), ProcessPickerCard());
    LoadRunningProcessesAsync();
}

void MainWindow::OnRefreshProcessPickerClicked(IInspectable const&, RoutedEventArgs const&) {
    LoadRunningProcessesAsync();
}

void MainWindow::OnCloseProcessPickerClicked(IInspectable const&, RoutedEventArgs const&) {
    ::BusterVPN::MotionHelper::HideModalAnimated(ProcessPickerOverlay(), ProcessPickerCard());
}

void MainWindow::OnProcessPickerSearchChanged(IInspectable const&, TextChangedEventArgs const&) {
    RenderProcessPickerList();
}

void MainWindow::OnRoutingToggleChanged(IInspectable const&, RoutedEventArgs const&) {
    if (suppressToggleEvents_) return;
    bypassLan_ = BypassLanToggle().IsOn();
    bypassRu_ = BypassRuToggle().IsOn();
    blockQuic_ = BlockQuicToggle().IsOn();
    UpdateKillSwitchSplitHint();
    PersistSettingsFromUi();
}

void MainWindow::OnRuleActionDirectClicked(IInspectable const&, RoutedEventArgs const&) {
    newRuleAction_ = "direct";
    UpdateRuleActionButtons();
}

void MainWindow::OnRuleActionProxyClicked(IInspectable const&, RoutedEventArgs const&) {
    newRuleAction_ = "proxy";
    UpdateRuleActionButtons();
}

void MainWindow::OnRuleActionBlockClicked(IInspectable const&, RoutedEventArgs const&) {
    newRuleAction_ = "block";
    UpdateRuleActionButtons();
}

void MainWindow::OnAddCustomRuleClicked(IInspectable const&, RoutedEventArgs const&) {
    std::string raw = ToUtf8(CustomRuleInput().Text());
    while (!raw.empty() && isspace(static_cast<unsigned char>(raw.front()))) raw.erase(raw.begin());
    while (!raw.empty() && isspace(static_cast<unsigned char>(raw.back()))) raw.pop_back();
    if (raw.empty() || raw.find(' ') != std::string::npos) {
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).ruleInvalidToast);
        return;
    }

    // Strip optional http(s):// prefix and trailing path so pasted URLs work effortlessly.
    if (raw.rfind("https://", 0) == 0) raw = raw.substr(8);
    else if (raw.rfind("http://", 0) == 0) raw = raw.substr(7);
    const std::string matchType = DetectRuleMatchType(raw);
    if (matchType != "ipCidr") {
        const auto slash = raw.find('/');
        if (slash != std::string::npos) raw = raw.substr(0, slash);
    }
    if (raw.empty()) {
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).ruleInvalidToast);
        return;
    }

    RoutingRuleEntry entry;
    entry.id = GenerateUuidV4();
    entry.value = raw;
    entry.matchType = DetectRuleMatchType(raw);
    entry.action = newRuleAction_;
    entry.enabled = true;
    entry.createdAtUtc = CurrentUtcIso8601();

    routingRules_.push_back(std::move(entry));
    CustomRuleInput().Text(L"");
    RenderCustomRulesList();
    PersistSettingsFromUi();
    ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).ruleAddedToast);
}

void MainWindow::OnRoutingReconnectClicked(IInspectable const&, RoutedEventArgs const&) {
    if (savePending_ || presetPending_.load() || !statusKnown_ || lastSettingsJson_.empty() ||
        coreVerificationInFlight_.load() || coreUpdateInFlight_.load() || updateInstallInFlight_.load() ||
        EqualsIgnoreCase(currentStatus_, "connecting") || EqualsIgnoreCase(currentStatus_, "disconnecting") ||
        actionInFlight_.exchange(true)) {
        ShowBannerToast(::BusterVPN::Localization::Strings(CurrentLang()).waitOperation);
        return;
    }
    std::string targetId = selectedProfileId_;
    if (targetId.empty() && !profiles_.empty()) {
        targetId = profiles_.front().id;
    }
    if (targetId.empty()) {
        actionInFlight_.store(false);
        return;
    }

    ++smartSeq_;
    ++statusSeq_;
    const bool tunEnabled = TunToggle().IsOn();
    const bool sysProxy = ProxyToggle().IsOn();
    const bool killSwitch = KillSwitchToggle().IsOn();
    const auto lang = CurrentLang();
    ApplyStatusToUi("connecting", activeProfileName_);
    ShowBannerToast(::BusterVPN::Localization::Strings(lang).reconnectingToast);

    RunWorker([targetId, tunEnabled, sysProxy, killSwitch, lang]() {
        std::string errorMsg;
        uint16_t connectedPort = 0;
        bool missingAds = false;
        ::BusterVPN::PipeClient client;

        client.DisconnectTunnel();
        ::BusterVPN::FfiBridge::DisableWinInetProxy();
        Sleep(450);

        const std::string buildJson = ::BusterVPN::FfiBridge::BuildConnectParamsJson(
            targetId,
            tunEnabled,
            sysProxy,
            killSwitch
        );
        JsonObject buildObj;
        if (!JsonObject::TryParse(ToHString(buildJson), buildObj) ||
            !buildObj.GetNamedBoolean(L"ok", false)) {
            errorMsg = buildObj.HasKey(L"error")
                ? ToUtf8(buildObj.GetNamedString(L"error", L"Failed to build connect params"))
                : buildJson;
        } else {
            const auto dataObj = buildObj.GetNamedObject(L"data");
            missingAds = dataObj.GetNamedBoolean(L"adblock_ruleset_missing", false);
            const auto connectParams = dataObj.GetNamedObject(L"connect_params");
            const uint16_t httpPort = static_cast<uint16_t>(dataObj.GetNamedNumber(L"http_port", 0));
            const uint16_t socksPort = static_cast<uint16_t>(dataObj.GetNamedNumber(L"socks_port", 0));

            const auto connRes = client.ConnectTunnel(ToUtf8(connectParams.Stringify()));
            if (!connRes.ok()) {
                ::BusterVPN::FfiBridge::DisableWinInetProxy();
                errorMsg = connRes.errorMessage;
            } else {
                connectedPort = httpPort;
                if (sysProxy) {
                    const int32_t proxyRc = ::BusterVPN::FfiBridge::EnableWinInetProxy(httpPort, socksPort);
                    if (proxyRc != 0) {
                        client.DisconnectTunnel();
                        ::BusterVPN::FfiBridge::DisableWinInetProxy();
                        connectedPort = 0;
                        errorMsg = ::BusterVPN::WideToUtf8(::BusterVPN::Localization::Strings(lang).wininetRollbackError);
                    }
                }
            }
        }

        return [missingAds, errorMsg, connectedPort](MainWindow* self) {
            if (missingAds) self->ShowBannerToast(::BusterVPN::Localization::Strings(self->CurrentLang()).missingAds);
            self->activeHttpPort_ = connectedPort;
            if (!errorMsg.empty()) {
                self->ShowError(errorMsg);
            } else {
                self->ClearError();
                self->externalIp_.clear();
                self->externalCountry_.clear();
                self->externalCountryCode_.clear();
                self->externalIsp_.clear();
                self->hasLeakSnapshot_ = false;
                self->externalIpError_ = false;
                if (self->ipRefreshTimer_) {
                    self->ipAutoRetryPending_ = true;
                    self->ipRefreshTimer_.Stop();
                    self->ipRefreshTimer_.Interval(std::chrono::milliseconds(1200));
                    self->ipRefreshTimer_.Start();
                    if (!self->windowHidden_ && !self->windowMinimized_) {
                        ::BusterVPN::MotionHelper::StartSpin(self->IpRefreshIcon(), 720);
                    }
                    if (self->ExternalIpRefreshButton()) {
                        self->ExternalIpRefreshButton().IsEnabled(false);
                    }
                }
                self->RenderExternalIpBar();
            }
            self->PollServiceStatus();
        };
    }, &MainWindow::actionInFlight_, [](MainWindow* self) {
        self->PollServiceStatus();
        self->ShowErrorW(::BusterVPN::Localization::Strings(self->CurrentLang()).workerError);
    });
}

} // namespace winrt::BusterVPN::implementation
