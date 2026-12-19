#if defined(BUSTER_USE_PCH)
#include "pch.h"
#endif

#include "PipeClient.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <sstream>
#include <thread>

namespace BusterVPN {

namespace {

class ScopedHandle final {
public:
    explicit ScopedHandle(HANDLE h = INVALID_HANDLE_VALUE) noexcept : handle_(h) {}
    ~ScopedHandle() { reset(); }

    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;

    ScopedHandle(ScopedHandle&& other) noexcept : handle_(other.handle_) {
        other.handle_ = INVALID_HANDLE_VALUE;
    }
    ScopedHandle& operator=(ScopedHandle&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = other.handle_;
            other.handle_ = INVALID_HANDLE_VALUE;
        }
        return *this;
    }

    void reset() noexcept {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
    }

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept {
        return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
    }

private:
    HANDLE handle_;
};

DWORD RemainingTimeoutMs(
    std::chrono::steady_clock::time_point deadline,
    DWORD fallbackZero = 0
) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return fallbackZero;
    }
    const auto diff = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    return static_cast<DWORD>(std::min<long long>(diff, 0x7FFFFFFF));
}

} // namespace

PipeClient::PipeClient(std::wstring pipeName, size_t maxRecordBytes)
    : pipeName_(std::move(pipeName)), maxRecordBytes_(maxRecordBytes) {}

bool PipeClient::IsServiceAvailable() const {
    if (WaitNamedPipeW(pipeName_.c_str(), 50)) {
        return true;
    }
    const DWORD err = GetLastError();
    if (err == ERROR_PIPE_BUSY) {
        return true;
    }
    ScopedHandle h(CreateFileW(
        pipeName_.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED,
        nullptr
    ));
    return h.valid();
}

std::string PipeClient::EscapeJsonString(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char ch : value) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20) {
                char buf[7];
                snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                out += buf;
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

PipeResult PipeClient::WriteAllOverlapped(
    HANDLE pipeHandle,
    const std::string& payload,
    DWORD timeoutMs
) {
    PipeResult result;
    ScopedHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) {
        result.error = PipeError::WriteFailed;
        result.win32Error = GetLastError();
        result.errorMessage = "Failed to create overlapped write event";
        return result;
    }

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    size_t offset = 0;
    while (offset < payload.size()) {
        ResetEvent(event.get());
        OVERLAPPED ov{};
        ov.hEvent = event.get();

        const DWORD remainingBytes = static_cast<DWORD>(
            std::min<size_t>(payload.size() - offset, 64u * 1024u)
        );
        DWORD written = 0;
        const BOOL immediate = WriteFile(
            pipeHandle,
            payload.data() + offset,
            remainingBytes,
            &written,
            &ov
        );

        if (!immediate) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                result.error = PipeError::WriteFailed;
                result.win32Error = err;
                result.errorMessage = "WriteFile failed on named pipe";
                return result;
            }

            const DWORD waitMs = RemainingTimeoutMs(deadline, 0);
            const DWORD waitRes = WaitForSingleObject(event.get(), waitMs);
            if (waitRes == WAIT_TIMEOUT) {
                CancelIoEx(pipeHandle, &ov);
                GetOverlappedResult(pipeHandle, &ov, &written, TRUE);
                result.error = PipeError::Timeout;
                result.win32Error = WAIT_TIMEOUT;
                result.errorMessage = "Timed out writing IPC request to named pipe";
                return result;
            }
            if (waitRes != WAIT_OBJECT_0) {
                CancelIoEx(pipeHandle, &ov);
                result.error = PipeError::WriteFailed;
                result.win32Error = GetLastError();
                result.errorMessage = "WaitForSingleObject failed during pipe write";
                return result;
            }

            if (!GetOverlappedResult(pipeHandle, &ov, &written, FALSE)) {
                result.error = PipeError::WriteFailed;
                result.win32Error = GetLastError();
                result.errorMessage = "GetOverlappedResult failed during pipe write";
                return result;
            }
        }

        if (written == 0) {
            result.error = PipeError::WriteFailed;
            result.errorMessage = "Pipe write made zero progress";
            return result;
        }
        offset += written;
    }

    return result;
}

PipeResult PipeClient::ReadBoundedLineOverlapped(
    HANDLE pipeHandle,
    size_t maxPayloadBytes,
    DWORD timeoutMs
) {
    PipeResult result;
    if (pipeHandle == INVALID_HANDLE_VALUE || pipeHandle == nullptr || maxPayloadBytes == 0) {
        result.error = PipeError::InvalidArgument;
        result.errorMessage = "Invalid pipe handle or maxPayloadBytes";
        return result;
    }

    ScopedHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) {
        result.error = PipeError::ReadFailed;
        result.win32Error = GetLastError();
        result.errorMessage = "Failed to create overlapped read event";
        return result;
    }

    const size_t maxWireBytes = maxPayloadBytes + 1;
    std::string buffer;
    buffer.reserve(std::min<size_t>(maxWireBytes, 4096));

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    std::array<char, 4096> chunk{};
    bool sawNewline = false;

    while (buffer.size() < maxWireBytes) {
        const size_t budget = maxWireBytes - buffer.size();
        const DWORD toRead = static_cast<DWORD>(std::min<size_t>(chunk.size(), budget));

        ResetEvent(event.get());
        OVERLAPPED ov{};
        ov.hEvent = event.get();

        DWORD bytesRead = 0;
        const BOOL immediate = ReadFile(pipeHandle, chunk.data(), toRead, &bytesRead, &ov);
        if (!immediate) {
            const DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF || err == ERROR_PIPE_NOT_CONNECTED) {
                break;
            }
            if (err == ERROR_MORE_DATA) {
                // In byte mode this normally does not happen, but if message-mode pipe returns MORE_DATA,
                // bytesRead holds the partial chunk and we continue within our strict byte budget.
            } else if (err == ERROR_IO_PENDING) {
                const DWORD waitMs = RemainingTimeoutMs(deadline, 0);
                const DWORD waitRes = WaitForSingleObject(event.get(), waitMs);
                if (waitRes == WAIT_TIMEOUT) {
                    CancelIoEx(pipeHandle, &ov);
                    GetOverlappedResult(pipeHandle, &ov, &bytesRead, TRUE);
                    result.error = PipeError::Timeout;
                    result.win32Error = WAIT_TIMEOUT;
                    result.errorMessage = "Timed out reading IPC response from named pipe";
                    return result;
                }
                if (waitRes != WAIT_OBJECT_0) {
                    CancelIoEx(pipeHandle, &ov);
                    result.error = PipeError::ReadFailed;
                    result.win32Error = GetLastError();
                    result.errorMessage = "WaitForSingleObject failed during pipe read";
                    return result;
                }
                if (!GetOverlappedResult(pipeHandle, &ov, &bytesRead, FALSE)) {
                    const DWORD ovErr = GetLastError();
                    if (ovErr == ERROR_BROKEN_PIPE || ovErr == ERROR_HANDLE_EOF || ovErr == ERROR_PIPE_NOT_CONNECTED) {
                        break;
                    }
                    if (ovErr != ERROR_MORE_DATA) {
                        result.error = PipeError::ReadFailed;
                        result.win32Error = ovErr;
                        result.errorMessage = "GetOverlappedResult failed during pipe read";
                        return result;
                    }
                }
            } else {
                result.error = PipeError::ReadFailed;
                result.win32Error = err;
                result.errorMessage = "ReadFile failed on named pipe";
                return result;
            }
        }

        if (bytesRead == 0) {
            break;
        }

        const auto nlPos = std::find(chunk.begin(), chunk.begin() + bytesRead, '\n');
        if (nlPos != chunk.begin() + bytesRead) {
            const size_t beforeNl = static_cast<size_t>(nlPos - chunk.begin());
            buffer.append(chunk.data(), beforeNl);
            sawNewline = true;
            break;
        }

        buffer.append(chunk.data(), bytesRead);
    }

    if (buffer.empty() && !sawNewline) {
        result.error = PipeError::UnexpectedEof;
        result.errorMessage = "Unexpected EOF while reading from named pipe";
        return result;
    }

    if (sawNewline) {
        if (!buffer.empty() && buffer.back() == '\r') {
            buffer.pop_back();
        }
        if (buffer.size() > maxPayloadBytes) {
            result.error = PipeError::OversizedRecord;
            result.errorMessage = "IPC record exceeded maximum allowed byte limit";
            return result;
        }
        result.error = PipeError::Ok;
        result.responseLine = std::move(buffer);
        return result;
    }

    if (buffer.size() > maxPayloadBytes) {
        result.error = PipeError::OversizedRecord;
        result.errorMessage = "IPC record exceeded maximum allowed byte limit";
        return result;
    }

    // Unterminated final record at clean EOF within budget
    result.error = PipeError::Ok;
    result.responseLine = std::move(buffer);
    return result;
}

PipeResult PipeClient::SendRequest(
    const std::string& method,
    const std::string& paramsJsonOrNull,
    DWORD readTimeoutMs
) {
    PipeResult result;
    if (method.empty()) {
        result.error = PipeError::InvalidArgument;
        result.errorMessage = "IPC method name cannot be empty";
        return result;
    }

    ScopedHandle pipe;
    const auto connectDeadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(kDefaultConnectTimeoutMs);

    while (true) {
        HANDLE h = CreateFileW(
            pipeName_.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            nullptr
        );
        if (h != INVALID_HANDLE_VALUE) {
            pipe = ScopedHandle(h);
            break;
        }

        const DWORD err = GetLastError();
        if (std::chrono::steady_clock::now() >= connectDeadline) {
            result.error = PipeError::OpenFailed;
            result.win32Error = err;
            result.errorMessage = "Failed to open BusterVPNService named pipe";
            return result;
        }

        if (err == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(pipeName_.c_str(), 100);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    const uint64_t reqId = nextId_.fetch_add(1, std::memory_order_relaxed);
    const std::string& paramsSlice = paramsJsonOrNull.empty() ? std::string("null") : paramsJsonOrNull;

    std::ostringstream oss;
    oss << "{\"id\":" << reqId
        << ",\"method\":\"" << EscapeJsonString(method)
        << "\",\"params\":" << paramsSlice << "}\n";
    const std::string requestLine = oss.str();

    PipeResult writeRes = WriteAllOverlapped(pipe.get(), requestLine, kDefaultWriteTimeoutMs);
    if (!writeRes.ok()) {
        return writeRes;
    }

    PipeResult readRes = ReadBoundedLineOverlapped(pipe.get(), maxRecordBytes_, readTimeoutMs);
    if (!readRes.ok()) {
        return readRes;
    }

    if (readRes.responseLine.empty()) {
        readRes.error = PipeError::EmptyResponse;
        readRes.errorMessage = "Empty response from BusterVPNService";
        return readRes;
    }

    return readRes;
}

PipeResult PipeClient::Ping() {
    return SendRequest("Ping", "null");
}

PipeResult PipeClient::GetStatus() {
    return SendRequest("GetStatus", "null");
}

PipeResult PipeClient::ConnectTunnel(const std::string& connectParamsJson) {
    return SendRequest("ConnectTunnel", connectParamsJson, 30000);
}

PipeResult PipeClient::DisconnectTunnel() {
    return SendRequest("DisconnectTunnel", "null", 15000);
}

PipeResult PipeClient::GetLogs() {
    return SendRequest("GetLogs", "null");
}

PipeResult PipeClient::SetAutoConnectOnBoot(bool enabled) {
    return SendRequest("SetAutoConnectOnBoot", enabled ? "true" : "false");
}

std::future<PipeResult> PipeClient::PingAsync() {
    return std::async(std::launch::async, [this]() { return Ping(); });
}

std::future<PipeResult> PipeClient::GetStatusAsync() {
    return std::async(std::launch::async, [this]() { return GetStatus(); });
}

std::future<PipeResult> PipeClient::ConnectTunnelAsync(std::string connectParamsJson) {
    return std::async(std::launch::async, [this, p = std::move(connectParamsJson)]() {
        return ConnectTunnel(p);
    });
}

std::future<PipeResult> PipeClient::DisconnectTunnelAsync() {
    return std::async(std::launch::async, [this]() { return DisconnectTunnel(); });
}

std::future<PipeResult> PipeClient::GetLogsAsync() {
    return std::async(std::launch::async, [this]() { return GetLogs(); });
}

std::future<PipeResult> PipeClient::SetAutoConnectOnBootAsync(bool enabled) {
    return std::async(std::launch::async, [this, enabled]() {
        return SetAutoConnectOnBoot(enabled);
    });
}

} // namespace BusterVPN
