// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

#include <mutex>

namespace yadt {

/// What a running job tells the screen, and the screen tells the job.
class Job {
public:
    std::atomic<bool> cancel { false };
    std::atomic<u64> done { 0 }, total { 0 };
    std::atomic<u64> checked { 0 }, toCheck { 0 }; ///< Bytes that are read back afterwards.
    std::atomic<u64> filesDone { 0 }, filesTotal { 0 };

    void check() const
    {
        if (cancel)
            throw Cancelled();
    }
    /// The step or file that it is busy with.
    void say(const std::string& text);
    std::string current() const;
    /// Something went wrong, but the job goes on.
    void problem(const std::string& text);
    std::vector<std::string> problems() const;

private:
    mutable std::mutex mutex_;
    std::string current_;
    std::vector<std::string> problems_;
};

} // namespace yadt
