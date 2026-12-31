// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <string_view>

namespace nfsmw::core {

enum class LogLevel { Info, Warn, Error };

void log(LogLevel level, std::string_view message);
void logInfo(std::string_view message);
void logWarn(std::string_view message);
void logError(std::string_view message);

}  // namespace nfsmw::core
