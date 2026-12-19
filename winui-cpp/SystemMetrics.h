#pragma once

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace BusterVPN {

inline constexpr size_t kMaxLogLines = 400;

struct ProcessMemoryInfo {
    double mb = 0.0;
    bool running = false;
    bool accessDenied = false;
};

struct MemorySnapshot {
    double clientMb = 0.0;
    ProcessMemoryInfo singBox{};
    ProcessMemoryInfo xray{};
    double singBoxMb = 0.0;
    double xrayMb = 0.0;
};

class SystemMetrics final {
public:
    /// Samples PrivateUsage (matching Task Manager Memory) for the UI process, `sing-box.exe`, and `xray.exe`.
    static MemorySnapshot SampleMemoryUsage();

    /// Strips ANSI CSI escape sequences (both `\x1b[...m` and bare `[36m`/`[0m` leftovers) and trailing `\r`/`\n`.
    [[nodiscard]] static std::string SanitizeLogLine(const std::string& raw);
};

/// Thread-safe bounded ring buffer capped strictly at `kMaxLogLines` (400 entries).
class LogRingBuffer final {
public:
    explicit LogRingBuffer(size_t capacity = kMaxLogLines);

    void Push(std::string line);
    void ReplaceAll(std::vector<std::string> lines);
    [[nodiscard]] std::vector<std::string> Snapshot() const;
    [[nodiscard]] size_t Size() const;

private:
    size_t capacity_;
    mutable std::mutex mutex_;
    std::deque<std::string> entries_;
};

} // namespace BusterVPN
