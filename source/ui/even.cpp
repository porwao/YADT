// SPDX-License-Identifier: GPL-3.0-or-later
#include "even.hpp"

#include <utility>
#include <vector>

namespace yadt::ui {

namespace {

struct Waiting {
    retro_time_t from; ///< In microseconds.
    std::function<void()> run;
};
std::vector<Waiting> waiting;

class Window : public brls::View {
public:
    explicit Window(brls::AppletFrame* page) : page_(page)
    {
        page_->setParent(this);
        page_->setHeaderStyle(brls::HeaderStyle::POPUP);
        registerAction("Back", brls::Key::B, [] {
            brls::Application::popView();
            return true;
        });
    }
    ~Window() override { delete page_; }

    void draw(NVGcontext* vg, int, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
    {
        const auto box = [&](unsigned left, unsigned across, NVGcolor color) {
            nvgFillColor(vg, a(color));
            nvgBeginPath(vg);
            nvgRect(vg, left, y, across, height);
            nvgFill(vg);
        };
        const unsigned edge = style->PopupFrame.edgePadding;
        box(0, width, ctx->theme->dropdownBackgroundColor);
        box(edge, width - 2 * edge, ctx->theme->backgroundColorRGB);
        nvgSave(vg);
        nvgScissor(vg, edge, 0, style->PopupFrame.contentWidth, height);
        page_->frame(ctx);
        nvgRestore(vg);
    }
    void layout(NVGcontext*, brls::Style* style, brls::FontStash*) override
    {
        page_->setBoundaries(style->PopupFrame.edgePadding, 0, style->PopupFrame.contentWidth, getHeight());
        page_->invalidate();
    }
    brls::View* getDefaultFocus() override { return page_->getDefaultFocus(); }
    void willAppear(bool reset) override { page_->willAppear(reset); }
    void willDisappear(bool reset) override { page_->willDisappear(reset); }
    bool isTranslucent() override { return true; }

private:
    brls::AppletFrame* page_;
};

} // namespace

void later(std::function<void()> run) { waiting.push_back({ 0, std::move(run) }); }

void deleteLater(brls::View* view)
{
    waiting.push_back({ cpu_features_get_time_usec() + 1000000, [view] { delete view; } });
}

void runLater()
{
    std::vector<Waiting> due;
    const retro_time_t now = cpu_features_get_time_usec();
    for (std::size_t i = 0; i < waiting.size();) {
        if (now < waiting[i].from) {
            i++;
            continue;
        }
        due.push_back(std::move(waiting[i]));
        waiting.erase(waiting.begin() + static_cast<std::ptrdiff_t>(i));
    }
    for (const Waiting& one : due) // May add more.
        one.run();
}

void keepScrollBars()
{
    for (const auto variant : { brls::ThemeVariant::LIGHT, brls::ThemeVariant::DARK }) {
        brls::Theme* theme = brls::Application::getThemeVariantsWrapper()->getTheme(variant);
        theme->scrollBarAlphaFull = theme->scrollBarAlphaNormal = 0.35f; // borealis starts no animation between equal values.
    }
}

void openWindow(brls::AppletFrame* page, const std::string& title, const std::string& left, const std::string& right)
{
    page->setTitle(title);
    page->setSubtitle(left, right);
    brls::Application::pushView(new Even<Window>(page));
}

} // namespace yadt::ui
