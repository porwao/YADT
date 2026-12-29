// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace yadt {

/// Starts a new log file. Without it, lines are dropped.
void openLog(const std::string& path);
/// Writes a line at once, so that the log survives a crash.
void logLine(const std::string& text);

} // namespace yadt
