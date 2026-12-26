#include "../PipeClient.h"
#include "../FfiBridge.h"
#include "../Localization.h"
#include "../SystemMetrics.h"
#include "../TrayAndHotkey.h"

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::wstring MakeUniquePipeName(const wchar_t* suffix) {
    return std::wstring(LR"(\\.\pipe\BusterVpnTest_)") +
           std::to_wstring(GetCurrentProcessId()) + L"_" + suffix;
}

void RunServerAndTest(
    const std::wstring& pipeName,
    const std::string& responseBytes,
    DWORD delayBeforeWriteMs,
    bool closeWithoutWrite,
    size_t clientMaxBytes,
    DWORD clientTimeoutMs,
    BusterVPN::PipeError expectedError,
    const std::string& expectedLine = ""
) {
    HANDLE serverPipe = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1,
        4096,
        4096,
        0,
        nullptr
    );
    assert(serverPipe != INVALID_HANDLE_VALUE);

    std::thread serverThread([=]() {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        BOOL ok = ConnectNamedPipe(serverPipe, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            WaitForSingleObject(ov.hEvent, 5000);
        }
        CloseHandle(ov.hEvent);

        char reqBuf[1024]{};
        OVERLAPPED rov{};
        rov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD readBytes = 0;
        if (!ReadFile(serverPipe, reqBuf, sizeof(reqBuf), &readBytes, &rov) &&
            GetLastError() == ERROR_IO_PENDING) {
            WaitForSingleObject(rov.hEvent, 2000);
            GetOverlappedResult(serverPipe, &rov, &readBytes, FALSE);
        }
        CloseHandle(rov.hEvent);

        if (delayBeforeWriteMs > 0) {
            Sleep(delayBeforeWriteMs);
        }

        if (!closeWithoutWrite && !responseBytes.empty()) {
            OVERLAPPED wov{};
            wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            DWORD written = 0;
            if (!WriteFile(
                    serverPipe,
                    responseBytes.data(),
                    static_cast<DWORD>(responseBytes.size()),
                    &written,
                    &wov
                ) &&
                GetLastError() == ERROR_IO_PENDING) {
                WaitForSingleObject(wov.hEvent, 2000);
                GetOverlappedResult(serverPipe, &wov, &written, FALSE);
            }
            FlushFileBuffers(serverPipe);
            CloseHandle(wov.hEvent);
        }

        DisconnectNamedPipe(serverPipe);
        CloseHandle(serverPipe);
    });

    BusterVPN::PipeClient client(pipeName, clientMaxBytes);
    const auto res = client.SendRequest("Ping", "null", clientTimeoutMs);
    serverThread.join();

    assert(res.error == expectedError);
    if (expectedError == BusterVPN::PipeError::Ok) {
        assert(res.responseLine == expectedLine);
    }
}

void TestFfiBridgeStage2() {
    buster_free_string(nullptr);
    const auto capabilities = BusterVPN::FfiBridge::GetFeatureCapabilitiesJson();
    assert(capabilities.find("adblock_ruleset_present") != std::string::npos);
    assert(capabilities.find("Quad9") != std::string::npos);
    assert(BusterVPN::FfiBridge::TakeStorageWarningsJson() == "[]");
    // Run storage operations only in the smoke harness's fresh sandbox.
    if (GetEnvironmentVariableW(L"BUSTER_SMOKE_EMPTY_STORE", nullptr, 0) &&
        GetEnvironmentVariableW(L"BUSTERVPN_DATA_DIR", nullptr, 0)) {
        const auto refresh = BusterVPN::FfiBridge::RefreshDueSubscriptionsJson(false);
        assert(refresh.find("\"checked\":0") != std::string::npos);
        const auto diagnostics = BusterVPN::FfiBridge::ExportDiagnosticsZipJson(nullptr);
        assert(diagnostics.find("\"ok\":true") != std::string::npos);
    }

    BusterVPN::FfiString nullResp(buster_parse_share_link_json(nullptr));
    assert(nullResp);
    assert(nullResp.to_string().find("\"ok\":false") != std::string::npos);

    const std::string valid = BusterVPN::FfiBridge::ParseShareLinkJson(
        "vless://11111111-1111-4111-8111-111111111111@1.2.3.4:443?security=reality&pbk=testkey&sni=example.com#WinUITest"
    );
    assert(valid.find("\"ok\":true") != std::string::npos);

    const std::string searchRes = BusterVPN::FfiBridge::FuzzySearchProfilesJson("кс");
    assert(searchRes.find("\"ok\":true") != std::string::npos);
    assert(searchRes.find("kill_switch") != std::string::npos);

    const std::string conflictsRes = BusterVPN::FfiBridge::CheckConflictsJson(true);
    assert(conflictsRes.find("\"ok\":true") != std::string::npos);
}

void TestSystemMetricsAndRingBuffer() {
    const auto mem = BusterVPN::SystemMetrics::SampleMemoryUsage();
    assert(mem.clientMb > 0.0);

    BusterVPN::LogRingBuffer ring(400);
    for (int i = 0; i < 450; ++i) {
        ring.Push("line-" + std::to_string(i));
    }
    assert(ring.Size() == 400);
    const auto snap = ring.Snapshot();
    assert(snap.front() == "line-50");
    assert(snap.back() == "line-449");
}

void TestTrayAndHotkeyLifecycle() {
    BusterVPN::TrayAndHotkey tray;
    assert(tray.Initialize({}));
    assert(tray.IsInitialized());
    tray.UpdateStatus(BusterVPN::TrayConnectionVisual::Connected, L"BusterVPN — Подключён");
    tray.Shutdown();
    assert(!tray.IsInitialized());
    assert(!tray.IsHotkeyRegistered());
}

void TestUtf8Roundtrip() {
    const std::string statusUtf8 = "Отключён";
    const std::wstring statusWide = BusterVPN::Utf8ToWide(statusUtf8);
    assert(statusWide == L"\u041E\u0442\u043A\u043B\u044E\u0447\u0451\u043D");
    assert(BusterVPN::WideToUtf8(statusWide) == statusUtf8);

    const std::string themeUtf8 = "Кибер-индиго";
    const std::wstring themeWide = BusterVPN::Utf8ToWide(themeUtf8);
    assert(themeWide == L"\u041A\u0438\u0431\u0435\u0440-\u0438\u043D\u0434\u0438\u0433\u043E");
    assert(BusterVPN::WideToUtf8(themeWide) == themeUtf8);

    const std::string sparkleUtf8 = "✨";
    const std::wstring sparkleWide = BusterVPN::Utf8ToWide(sparkleUtf8);
    assert(sparkleWide == L"\u2728");
    assert(BusterVPN::WideToUtf8(sparkleWide) == sparkleUtf8);

    // ANSI escape and bare SGR stripping tests
    const std::string dirty1 = "\x1b[36mINFO\x1b[0m sing-box started\r\n";
    assert(BusterVPN::SystemMetrics::SanitizeLogLine(dirty1) == "INFO sing-box started");
    const std::string dirty2 = "[36mINFO[0m [38;5;244mconn[0m ok\r";
    assert(BusterVPN::SystemMetrics::SanitizeLogLine(dirty2) == "INFO conn ok");
    const std::string dirty3 = "INFO [37m[1455208843 79ms][0m inbound/mixed[socks-in >> proxy]";
    assert(BusterVPN::SystemMetrics::SanitizeLogLine(dirty3) == "INFO [1455208843 79ms] inbound/mixed[socks-in >> proxy]");
    const std::string dirty4 = "[1m[36mINFO[0m [2m[37m[1455208843 79ms][0m [38:2:255:255:255mrgb[0m";
    assert(BusterVPN::SystemMetrics::SanitizeLogLine(dirty4) == "INFO [1455208843 79ms] rgb");
    const std::string dirty5 = "^[[37m[1455208843 79ms]^[[0m \xC2\x9B""36mOK\xC2\x9B""0m";
    assert(BusterVPN::SystemMetrics::SanitizeLogLine(dirty5) == "[1455208843 79ms] OK");

    // Localization RU/EN sanity
    assert(std::wstring(BusterVPN::Localization::Strings(BusterVPN::AppLang::En).tabMain) == L"Dashboard");
    assert(std::wstring(BusterVPN::Localization::Strings(BusterVPN::AppLang::Ru).tabMain) == L"Главная");
    assert(std::wstring(BusterVPN::Localization::ThemeName(BusterVPN::AppLang::En, "sunset-shimmer")) == L"Sunset Shimmer");
}

} // namespace

int main() {
    RunServerAndTest(
        MakeUniquePipeName(L"ok"),
        "{\"id\":1,\"result\":\"Pong\",\"error\":null}\n",
        0,
        false,
        2048,
        2000,
        BusterVPN::PipeError::Ok,
        "{\"id\":1,\"result\":\"Pong\",\"error\":null}"
    );
    RunServerAndTest(
        MakeUniquePipeName(L"exact"),
        "12345678\n",
        0,
        false,
        8,
        2000,
        BusterVPN::PipeError::Ok,
        "12345678"
    );
    RunServerAndTest(
        MakeUniquePipeName(L"over1"),
        "123456789\n",
        0,
        false,
        8,
        2000,
        BusterVPN::PipeError::OversizedRecord
    );
    RunServerAndTest(
        MakeUniquePipeName(L"huge"),
        std::string(64 * 1024, 'A') + "\n",
        0,
        false,
        16,
        2000,
        BusterVPN::PipeError::OversizedRecord
    );
    RunServerAndTest(
        MakeUniquePipeName(L"eof"),
        "",
        0,
        true,
        1024,
        2000,
        BusterVPN::PipeError::UnexpectedEof
    );
    RunServerAndTest(
        MakeUniquePipeName(L"timeout"),
        "{\"id\":1,\"result\":\"Late\"}\n",
        600,
        false,
        1024,
        100,
        BusterVPN::PipeError::Timeout
    );

    TestFfiBridgeStage2();
    TestSystemMetricsAndRingBuffer();
    TestTrayAndHotkeyLifecycle();
    TestUtf8Roundtrip();

    std::cout << "All Stage 2 PipeClient, FfiBridge, SystemMetrics, RingBuffer, and TrayAndHotkey smoke tests passed!" << std::endl;
    return 0;
}
