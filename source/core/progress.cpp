// SPDX-License-Identifier: GPL-3.0-or-later
#include "progress.hpp"

#include <algorithm>

namespace yadt {

// What an SD card usually needs, to start with.
constexpr double SecondsPerByte = 1 / 40e6, SecondsPerFile = 0.01;

constexpr double Step = 1; ///< Seconds between two measurements.

static double usual(double bytes, double files) { return bytes * SecondsPerByte + files * SecondsPerFile; }

void Progress::learn(double seconds, double bytes, double files)
{
    const double b = bytes * SecondsPerByte, f = files * SecondsPerFile;
    const double expected = b * byteCost_ + f * fileCost_;
    if (expected > 20 * seconds)
        return; // Something was skipped, not copied.
    // The card gets slower and faster over time, so nothing is ever certain.
    varianceBytes_ = std::min(varianceBytes_ + 0.001 * seconds, 4.0);
    varianceFiles_ = std::min(varianceFiles_ + 0.001 * seconds, 4.0);
    const double pb = varianceBytes_ * b + covariance_ * f, pf = covariance_ * b + varianceFiles_ * f;
    const double noise = 0.04 * seconds * seconds, sum = b * pb + f * pf + noise;
    const double error = seconds - expected;
    byteCost_ = std::max(0.02, byteCost_ + pb / sum * error);
    fileCost_ = std::max(0.02, fileCost_ + pf / sum * error);
    varianceBytes_ -= pb * pb / sum;
    varianceFiles_ -= pf * pf / sum;
    covariance_ -= pb * pf / sum;
}

void Progress::update(double now, Work done, Work total)
{
    const double all = usual(total.bytes, total.files);
    part_ = all > 0 ? std::min(usual(done.bytes, done.files) / all, 1.0) : 0;
    if (!started_ || done.bytes < before_.bytes || done.files < before_.files) { // A new job, or its next step.
        started_ = true;
        since_ = now;
        before_ = done;
        left_ = -1;
        return;
    }
    const double seconds = now - since_;
    if (seconds < Step)
        return;
    const double bytes = done.bytes - before_.bytes, files = done.files - before_.files;
    since_ = now;
    before_ = done;
    if (all > 0 && !bytes && !files && !bytesPerSecond_ && !filesPerSecond_)
        return; // Nothing came yet, so there is no speed to tell anything from.
    learn(seconds, bytes, files);

    const double share = bytesPerSecond_ || filesPerSecond_ ? 0.3 : 1;
    bytesPerSecond_ += share * (bytes / seconds - bytesPerSecond_);
    filesPerSecond_ += share * (files / seconds - filesPerSecond_);
    smallFiles_ = filesPerSecond_ * SecondsPerFile * fileCost_ > bytesPerSecond_ * SecondsPerByte * byteCost_;

    const double bytesLeft = total.bytes > done.bytes ? total.bytes - done.bytes : 0, filesLeft = total.files > done.files ? total.files - done.files : 0;
    const double estimate = bytesLeft * SecondsPerByte * byteCost_ + filesLeft * SecondsPerFile * fileCost_;
    // Counts down evenly and moves towards the newest estimate, instead of jumping.
    left_ = left_ < 0 ? estimate : std::max(0.0, left_ - seconds + 0.25 * (estimate - (left_ - seconds)));
}

} // namespace yadt
