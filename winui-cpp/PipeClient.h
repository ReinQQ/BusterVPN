#pragma once

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <future>
#include <string>

namespace BusterVPN {

inline constexpr wchar_t kDefaultPipeName[] = LR"(\\.\pipe\BusterVPNService)";
inline constexpr size_t kMaxIpcRecordBytes = 2u * 1024u * 1024u; // 2 MiB hard bound
inline constexpr DWORD kDefaultConnectTimeoutMs = 2000;
inline constexpr DWORD kDefaultWriteTimeoutMs = 4000;
inline constexpr DWORD kDefaultReadTimeoutMs = 12000;

enum class PipeError {
    Ok = 0,
    InvalidArgument,
    OpenFailed,
    WriteFailed,
    ReadFailed,
    Timeout,
    UnexpectedEof,
    OversizedRecord,
    EmptyResponse,
    ServiceError,
};

struct PipeResult {
    PipeError error = PipeError::Ok;
    DWORD win32Error = 0;
    std::string responseLine;
    std::string errorMessage;

    [[nodiscard]] bool ok() const noexcept { return error == PipeError::Ok; }
};

/// Async-capable Win32 overlapped Named Pipe client talking newline-delimited JSON to BusterVPNService.
class PipeClient final {
public:
    explicit PipeClient(
        std::wstring pipeName = kDefaultPipeName,
        size_t maxRecordBytes = kMaxIpcRecordBytes
    );

    [[nodiscard]] bool IsServiceAvailable() const;

    PipeResult SendRequest(
        const std::string& method,
        const std::string& paramsJsonOrNull = "null",
        DWORD readTimeoutMs = kDefaultReadTimeoutMs
    );

    PipeResult Ping();
    PipeResult GetStatus();
    PipeResult ConnectTunnel(const std::string& connectParamsJson);
    PipeResult DisconnectTunnel();
    PipeResult GetLogs();
    PipeResult SetAutoConnectOnBoot(bool enabled);

    std::future<PipeResult> PingAsync();
    std::future<PipeResult> GetStatusAsync();
    std::future<PipeResult> ConnectTunnelAsync(std::string connectParamsJson);
    std::future<PipeResult> DisconnectTunnelAsync();
    std::future<PipeResult> GetLogsAsync();
    std::future<PipeResult> SetAutoConnectOnBootAsync(bool enabled);

    /// Reads a single newline-delimited record from an overlapped pipe handle without
    /// reading or buffering more than `maxPayloadBytes + 1` bytes.
    static PipeResult ReadBoundedLineOverlapped(
        HANDLE pipeHandle,
        size_t maxPayloadBytes,
        DWORD timeoutMs
    );

private:
    std::wstring pipeName_;
    size_t maxRecordBytes_;
    std::atomic<uint64_t> nextId_{1};

    static std::string EscapeJsonString(const std::string& value);
    static PipeResult WriteAllOverlapped(
        HANDLE pipeHandle,
        const std::string& payload,
        DWORD timeoutMs
    );
};

} // namespace BusterVPN
