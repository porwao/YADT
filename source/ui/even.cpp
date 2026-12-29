// SPDX-License-Identifier: GPL-3.0-or-later
#include "even.hpp"

namespace yadt::ui {

namespace {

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

void openWindow(brls::AppletFrame* page, const std::string& title, const std::string& left, const std::string& right)
{
    page->setTitle(title);
    page->setSubtitle(left, right);
    brls::Application::pushView(new Even<Window>(page));
}

} // namespace yadt::ui
