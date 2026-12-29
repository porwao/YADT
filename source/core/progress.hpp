// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

namespace yadt {

/// How far a job is, how fast it is and how long it still takes.
///
/// A file takes time for its bytes, but also for being created: a card that writes 80 MB in a
/// second may create only 100 files in it. Going by the bytes alone, a folder of small files would
/// take many hours. So both costs are learned while the job runs.
class Progress {
public:
    struct Work {
        u64 bytes = 0, files = 0;
    };
    /// `now`: seconds from any start. Call it as often as you like.
    void update(double now, Work done, Work total);

    double part() const { return part_; } ///< 0 to 1
    double secondsLeft() const { return left_; } ///< Below 0: not known yet.
    double bytesPerSecond() const { return bytesPerSecond_; }
    double filesPerSecond() const { return filesPerSecond_; }
    /// Whether creating files takes longer than writing them at the moment.
    bool smallFiles() const { return smallFiles_; }

private:
    void learn(double seconds, double bytes, double files);

    bool started_ = false;
    double since_ = 0, part_ = 0, left_ = -1, bytesPerSecond_ = 0, filesPerSecond_ = 0;
    Work before_;
    bool smallFiles_ = false;
    // A Kalman filter: how many times the usual cost a byte and a file have, and how uncertain that is.
    double byteCost_ = 1, fileCost_ = 1, varianceBytes_ = 4, varianceFiles_ = 4, covariance_ = 0;
};

} // namespace yadt
