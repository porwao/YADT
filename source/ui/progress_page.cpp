// SPDX-License-Identifier: GPL-3.0-or-later
#include "progress_page.hpp"

#include <chrono>

namespace yadt::ui {

class Bar : public brls::View {
public:
    Bar() { setHeight(14); }
    float part = 0; ///< 0 to 1; below 0: not shown.
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style*, brls::FrameContext* ctx) override
    {
        if (part < 0)
            return;
        const auto box = [&](float length, NVGcolor color) {
            nvgBeginPath(vg);
            nvgFillColor(vg, a(color));
            nvgRoundedRect(vg, x, y, length, height, height / 2.0f);
            nvgFill(vg);
        };
        box(width, ctx->theme->separatorColor);
        if (part > 0)
            box(std::max<float>(height, width * std::min(part, 1.0f)), ctx->theme->listItemValueColor);
    }
};

ProgressPage::ProgressPage(const std::string& title) : AppletFrame(true, true)
{
    setTitle(title);
    setIcon("romfs:/gui_icon.png");
    auto* list = new brls::List();
    headline_ = new brls::Label(brls::LabelStyle::REGULAR, "Starting", true);
    bar_ = new Bar();
    details_ = new brls::Label(brls::LabelStyle::DESCRIPTION, " ", true);
    list->addView(headline_);
    list->addView(bar_);
    list->addView(details_);
    setContentView(list);
    ticker_ = new Ticker([this] { update(); });
    ticker_->start();
}

ProgressPage::~ProgressPage() { ticker_->stop(); }

void ProgressPage::show(const std::string& headline, double part, const std::string& details)
{
    if (headline_->getText() != headline)
        headline_->setText(headline);
    if (details_->getText() != details)
        details_->setText(details.empty() ? " " : details);
    bar_->part = part;
}

void openPage(brls::AppletFrame* page)
{
    brls::Application::pushView(page);
    page->registerAction("", brls::Key::PLUS, [] { return true; }, true);
    page->rebuildHints();
}

double clockTime() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string timeText(u64 seconds)
{
    if (seconds >= 3600)
        return std::to_string(seconds / 3600) + " h " + std::to_string(seconds / 60 % 60) + " min";
    return seconds >= 60 ? std::to_string(seconds / 60) + " min" : std::to_string(seconds) + " s";
}

std::string speedText(const Progress& progress)
{
    return (progress.smallFiles() ? std::to_string(static_cast<u64>(progress.filesPerSecond() + 0.5)) + " small files per second" : sizeText(progress.bytesPerSecond()) + "/s")
        + ", about " + timeText(progress.secondsLeft()) + " left";
}

std::string problemText(const std::vector<std::string>& problems, const std::string& file, std::size_t most)
{
    std::string text;
    for (std::size_t i = 0; i < problems.size() && i < most; i++)
        text += problems[i] + "\n";
    if (problems.size() > most)
        text += "and " + std::to_string(problems.size() - most) + " more, all in " + file;
    return text;
}

} // namespace yadt::ui
