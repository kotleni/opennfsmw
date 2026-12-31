// SPDX-License-Identifier: GPL-2.0-only
#include <core/log.hpp>
#include <cstdio>

namespace nfsmw::core {
namespace {

const char* levelName(LogLevel level) {
    switch (level) {
        case LogLevel::Info:
            return "info";
        case LogLevel::Warn:
            return "warn";
        case LogLevel::Error:
            return "error";
    }
    return "?";
}

}  // namespace

void log(LogLevel level, std::string_view message) {
    std::FILE* out = (level == LogLevel::Error) ? stderr : stdout;
    std::fprintf(out, "[%s] %.*s\n", levelName(level), static_cast<int>(message.size()),
                 message.data());
    std::fflush(out);
}

void logInfo(std::string_view message) { log(LogLevel::Info, message); }
void logWarn(std::string_view message) { log(LogLevel::Warn, message); }
void logError(std::string_view message) { log(LogLevel::Error, message); }

}  // namespace nfsmw::core
