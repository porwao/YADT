// SPDX-License-Identifier: GPL-3.0-or-later
#include "log.hpp"

#include <chrono>
#include <cstdio>
#include <mutex>

namespace yadt {

static std::mutex mutex;
static std::FILE* file;
static const auto start = std::chrono::steady_clock::now();

void openLog(const std::string& path)
{
    const std::lock_guard<std::mutex> lock(mutex);
    if (file)
        std::fclose(file);
    file = std::fopen(path.c_str(), "w");
}

void logLine(const std::string& text)
{
    const std::lock_guard<std::mutex> lock(mutex);
    if (!file)
        return;
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::fprintf(file, "%9.3f  %s\n", seconds, text.c_str());
    std::fflush(file);
}

} // namespace yadt
