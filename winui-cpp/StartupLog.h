#pragma once

#include <cstdint>
#include <string>

namespace BusterVPN {

class StartupLog {
public:
    static void Reset();
    static void Info(const std::string& step);
    static void Error(const std::string& step, int32_t hresult, const std::string& message);
};

} // namespace BusterVPN
