// SPDX-License-Identifier: GPL-3.0-or-later
//
// Plays jobs through on a made-up SD card and compares the time left with the time it really took.
#include "../source/core/progress.hpp"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace yadt;

static int failed = 0;

static void expect(bool good, const char* job, const char* what, double got, double wanted)
{
    if (!good) {
        failed++;
        std::printf("FAILED %s: %s: %.2f, expected about %.2f\n", job, what, got, wanted);
    }
}

/// `files`: their sizes in order. The card needs `perByte` and `perFile` seconds, a fifth more or less each time.
static void play(const char* job, const std::vector<u64>& files, double perByte, double perFile, double worst, bool small)
{
    std::mt19937 random(7);
    std::uniform_real_distribution<double> luck(0.8, 1.2);
    Progress::Work total;
    for (const u64 size : files)
        total = { total.bytes + size, total.files + 1 };

    struct Shown { double at, left, part; };
    std::vector<Shown> shown;
    Progress progress;
    Progress::Work done;
    double now = 0, next = 0;
    const auto look = [&] {
        for (; next <= now; next += 1 / 30.0) { // The screen asks many times a second.
            progress.update(next, done, total);
            shown.push_back({ next, progress.secondsLeft(), progress.part() });
        }
    };
    int smallTimes = 0, looks = 0;
    for (const u64 size : files) {
        for (u64 left = size; left;) {
            const u64 chunk = std::min<u64>(left, 4 << 20);
            now += chunk * perByte * luck(random);
            done.bytes += chunk;
            left -= chunk;
            look();
        }
        now += perFile * luck(random);
        done.files++;
        look();
        smallTimes += progress.smallFiles();
        looks++;
    }

    double error = 0, before = 0;
    for (const auto& moment : shown) {
        const double real = now - moment.at;
        expect(moment.part >= before && moment.part <= 1, job, "the bar goes back or too far", moment.part, before);
        before = moment.part;
        if (moment.at > std::min(20.0, now / 4) && moment.left >= 0)
            error = std::max(error, std::fabs(moment.left - real) / (real + 5));
    }
    expect(error < worst, job, "largest error of the time left", error, worst);
    expect((smallTimes * 2 > looks) == small, job, "says small files", double(smallTimes) / looks, small);
    std::printf("%-34s %6.0f s, time left at most %3.0f %% off\n", job, now, error * 100);
}

int main()
{
    // As on the console in the first test: 100 files a second, a few KB each, 5000 of them.
    play("small files", std::vector<u64>(5000, 3000), 1 / 50e6, 0.01, 0.35, true);
    play("small files, slow card", std::vector<u64>(5000, 3000), 1 / 20e6, 0.04, 0.5, true);
    play("one large file", { 12ULL << 30 }, 1 / 45e6, 0.02, 0.35, false);
    play("one large file, slow card", { 4ULL << 30 }, 1 / 12e6, 0.02, 0.5, false);

    // Small files first and then large ones, and the other way round: bytes alone say nothing.
    std::vector<u64> mixed(4000, 5000);
    mixed.insert(mixed.end(), 40, 100ULL << 20);
    play("small files, then large ones", mixed, 1 / 50e6, 0.01, 0.6, true);
    play("large files, then small ones", { mixed.rbegin(), mixed.rend() }, 1 / 50e6, 0.01, 0.6, true);

    // A new step of a job starts again from zero.
    Progress progress;
    progress.update(0, { 0, 0 }, { 100, 1 });
    progress.update(2, { 100, 1 }, { 100, 1 });
    progress.update(3, { 0, 0 }, { 500000000, 1 });
    expect(progress.secondsLeft() < 0, "next step", "time left not known yet", progress.secondsLeft(), -1);
    // Nothing to do, and nothing known.
    Progress empty;
    empty.update(0, {}, {});
    empty.update(5, {}, {});
    expect(empty.part() == 0 && empty.secondsLeft() == 0, "empty", "time left", empty.secondsLeft(), 0);

    yadt::Progress late; // The first bytes take a while.
    for (int second = 0; second < 30; second++)
        late.update(second, { 0, 0 }, { 80000000, 1 });
    expect(late.secondsLeft() < 0, "late", "time left not known yet", late.secondsLeft(), -1);
    late.update(30, { 8000000, 0 }, { 80000000, 1 });
    expect(late.secondsLeft() > 1, "late", "time left", late.secondsLeft(), 2);

    std::printf(failed ? "%d failed\n" : "all good\n", failed);
    return failed ? 1 : 0;
}
