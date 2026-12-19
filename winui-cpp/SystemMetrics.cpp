#if defined(BUSTER_USE_PCH)
#include "pch.h"
#endif

#include "SystemMetrics.h"

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <cwctype>

namespace BusterVPN {

namespace {

bool QueryProcessPrivateMb(DWORD pid, double& outMb, bool& outAccessDenied) {
    outMb = 0.0;
    outAccessDenied = false;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (proc == nullptr) {
        if (GetLastError() == ERROR_ACCESS_DENIED) {
            outAccessDenied = true;
        }
        return false;
    }

    PROCESS_MEMORY_COUNTERS_EX2 pmc2{};
    pmc2.cb = sizeof(pmc2);
    bool ok = false;
    if (GetProcessMemoryInfo(proc, reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc2), sizeof(pmc2)) &&
        pmc2.PrivateWorkingSetSize > 0) {
        outMb = static_cast<double>(pmc2.PrivateWorkingSetSize) / (1024.0 * 1024.0);
        ok = true;
    } else {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(proc, reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc), sizeof(pmc))) {
            const SIZE_T bytes = pmc.PrivateUsage > 0 ? pmc.PrivateUsage : pmc.WorkingSetSize;
            outMb = static_cast<double>(bytes) / (1024.0 * 1024.0);
            ok = true;
        } else if (GetLastError() == ERROR_ACCESS_DENIED) {
            outAccessDenied = true;
        }
    }

    CloseHandle(proc);
    return ok;
}

bool EqualsWideIgnoreCase(const wchar_t* a, const wchar_t* b) {
    while (*a != L'\0' && *b != L'\0') {
        if (std::towlower(*a) != std::towlower(*b)) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == *b;
}

bool TrySkipBareSgr(const std::string& s, size_t bracketIdx, size_t& endOut) {
    size_t j = bracketIdx + 1;
    if (j >= s.size()) return false;
    // Match `[<digits/;/:'s>m` (e.g. `[0m`, `[1m`, `[2m`, `[36m`, `[37m`, `[38;5;244m`, `[38:2:255:255:255m`).
    // Never matches timestamps like `[1455208843 79ms]` (has space + `s]`) or `[socks-in >> proxy]`.
    size_t digits = 0;
    while (j < s.size()) {
        const unsigned char ch = static_cast<unsigned char>(s[j]);
        if (std::isdigit(ch)) {
            ++digits;
            ++j;
        } else if (ch == ';' || ch == ':') {
            ++j;
        } else {
            break;
        }
    }
    if (digits > 0 && j < s.size() && s[j] == 'm') {
        endOut = j + 1;
        return true;
    }
    return false;
}

size_t SkipCsiSequenceAfterIntroducer(const std::string& s, size_t startIdx) {
    size_t j = startIdx;
    while (j < s.size()) {
        const unsigned char p = static_cast<unsigned char>(s[j]);
        if ((p >= '0' && p <= '9') || p == ';' || p == ':' || p == '?' || p == '>' || p == '=') {
            ++j;
        } else {
            if (p >= 0x40 && p <= 0x7E) {
                ++j;
            }
            break;
        }
    }
    return j;
}

} // namespace

MemorySnapshot SystemMetrics::SampleMemoryUsage() {
    MemorySnapshot snap{};
    bool selfDenied = false;
    QueryProcessPrivateMb(GetCurrentProcessId(), snap.clientMb, selfDenied);

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return snap;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            const bool isSingBox = EqualsWideIgnoreCase(entry.szExeFile, L"sing-box.exe");
            const bool isXray = EqualsWideIgnoreCase(entry.szExeFile, L"xray.exe");
            if (!isSingBox && !isXray) {
                continue;
            }
            auto& target = isSingBox ? snap.singBox : snap.xray;
            target.running = true;
            double mb = 0.0;
            bool denied = false;
            if (QueryProcessPrivateMb(entry.th32ProcessID, mb, denied)) {
                target.mb += mb;
            } else if (denied) {
                target.accessDenied = true;
            }
        } while (Process32NextW(snapshot, &entry));
    }

    CloseHandle(snapshot);
    snap.singBoxMb = snap.singBox.mb;
    snap.xrayMb = snap.xray.mb;
    return snap;
}

std::string SystemMetrics::SanitizeLogLine(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());

    size_t i = 0;
    while (i < raw.size()) {
        const unsigned char ch = static_cast<unsigned char>(raw[i]);
        // 1. Standard ESC sequences: CSI (`ESC [`), OSC (`ESC ] ... BEL/ST`), charset (`ESC (` / `ESC )`)
        if (ch == 0x1B) {
            if (i + 1 < raw.size() && raw[i + 1] == '[') {
                i = SkipCsiSequenceAfterIntroducer(raw, i + 2);
                continue;
            }
            if (i + 1 < raw.size() && raw[i + 1] == ']') {
                size_t j = i + 2;
                while (j < raw.size()) {
                    if (raw[j] == '\x07') {
                        ++j;
                        break;
                    }
                    if (raw[j] == 0x1B && j + 1 < raw.size() && raw[j + 1] == '\\') {
                        j += 2;
                        break;
                    }
                    ++j;
                }
                i = j;
                continue;
            }
            if (i + 2 < raw.size() && (raw[i + 1] == '(' || raw[i + 1] == ')')) {
                i += 3;
                continue;
            }
            ++i;
            continue;
        }
        // 2. 8-bit UTF-8 CSI (U+009B -> 0xC2 0x9B)
        if (ch == 0xC2 && i + 1 < raw.size() && static_cast<unsigned char>(raw[i + 1]) == 0x9B) {
            i = SkipCsiSequenceAfterIntroducer(raw, i + 2);
            continue;
        }
        // 3. Caret-escaped CSI (`^[[37m`, `^[[0m`)
        if (ch == '^' && i + 2 < raw.size() && raw[i + 1] == '[' && raw[i + 2] == '[') {
            size_t skipEnd = 0;
            if (TrySkipBareSgr(raw, i + 2, skipEnd)) {
                i = skipEnd;
                continue;
            }
        }
        // 4. Bare SGR leftovers where ESC was stripped (`[37m`, `[36m`, `[0m`, `[1m`, `[2m`, `[38;5;244m`, `[m`)
        if (ch == '[') {
            size_t skipEnd = 0;
            if (TrySkipBareSgr(raw, i, skipEnd)) {
                i = skipEnd;
                continue;
            }
            if (i + 1 < raw.size() && raw[i + 1] == 'm' &&
                (i + 2 >= raw.size() || raw[i + 2] == ' ' || raw[i + 2] == '[')) {
                i += 2;
                continue;
            }
        }
        if (ch == '\r' || ch == '\n') {
            ++i;
            continue;
        }
        out.push_back(static_cast<char>(ch));
        ++i;
    }

    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    return out;
}

LogRingBuffer::LogRingBuffer(size_t capacity)
    : capacity_(capacity == 0 ? kMaxLogLines : capacity) {}

void LogRingBuffer::Push(std::string line) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (entries_.size() >= capacity_) {
        entries_.pop_front();
    }
    entries_.push_back(std::move(line));
}

void LogRingBuffer::ReplaceAll(std::vector<std::string> lines) {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    const size_t start = lines.size() > capacity_ ? (lines.size() - capacity_) : 0;
    for (size_t i = start; i < lines.size(); ++i) {
        entries_.push_back(std::move(lines[i]));
    }
}

std::vector<std::string> LogRingBuffer::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::vector<std::string>(entries_.begin(), entries_.end());
}

size_t LogRingBuffer::Size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

} // namespace BusterVPN
