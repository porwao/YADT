// SPDX-License-Identifier: GPL-3.0-or-later
#include "job.hpp"

#include "log.hpp"

namespace yadt {

void Job::say(const std::string& text)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    current_ = text;
}

std::string Job::current() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return current_;
}

void Job::problem(const std::string& text)
{
    logLine("problem: " + text);
    const std::lock_guard<std::mutex> lock(mutex_);
    problems_.push_back(text);
}

std::vector<std::string> Job::problems() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return problems_;
}

} // namespace yadt
