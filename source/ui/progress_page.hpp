// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/progress.hpp"
#include "even.hpp"

#include <functional>
#include <string>
#include <vector>

namespace yadt::ui {

/// Calls `update` ten times a second, on the thread that draws. Delete it with `stop()`.
class Ticker : public brls::RepeatingTask {
public:
    explicit Ticker(std::function<void()> update) : RepeatingTask(100), update_(std::move(update)) {}
    void run(retro_time_t time) override
    {
        update_();
        RepeatingTask::run(time);
    }
private:
    std::function<void()> update_;
};

class Bar : public brls::View {
public:
    Bar() { setHeight(14); }
    float part = 0; ///< 0 to 1; below 0: not shown.
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override;
};

/// A page of text with a progress bar, for something that runs.
class ProgressPage : public Page {
public:
    explicit ProgressPage(const std::string& title);
    ~ProgressPage() override;

protected:
    /// Called ten times a second.
    virtual void update() = 0;
    /// `part`: 0 to 1; below 0 for no bar.
    void tell(const std::string& headline, double part, const std::string& details);

private:
    brls::Label* headline_;
    Bar* bar_;
    brls::Label* details_;
    Ticker* ticker_;
};

/// Without the + button, which would end the app, and what it is doing, at one touch.
void openPage(brls::AppletFrame* page);

/// Seconds since any start.
double clockTime();
/// "3 h 12 min"
std::string timeText(u64 seconds);
/// "45.0 MB/s, about 12 min left"
std::string speedText(const Progress& progress);
/// The first problems, `most` at most, and where all of them are.
std::string problemText(const std::vector<std::string>& problems, const std::string& file, std::size_t most = 12);

} // namespace yadt::ui
