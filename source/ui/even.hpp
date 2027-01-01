// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <borealis.hpp>

namespace yadt::ui {

/// borealis' animations write into the views that they move, and some go on after such a view is deleted. That would
/// change memory which belongs to something else by then. So these two wait: `later` for the round of animations to be
/// over, and `deleteLater` for all of them.
void later(std::function<void()> run);
void deleteLater(brls::View* view);
/// Does what has waited. Belongs into the main loop.
void runLater();
/// The scroll bars would fade for longer than it takes to leave a page, so they stay as they are.
void keepScrollBars();

/// borealis fades the frame, the title and the content of a page each by itself, and some colors not
/// at all, so that parts of a page were there before others. This fades the whole page as one.
template <typename Page>
class Even : public Page {
public:
    using Page::Page;
    void show(std::function<void(void)> done, bool animated = true, brls::ViewAnimation animation = brls::ViewAnimation::FADE) override
    {
        brls::View::show(std::move(done), animated, animation);
        showing_ = true;
        if (waiting_)
            willAppear(reset_);
    }
    void hide(std::function<void(void)> done, bool animated = true, brls::ViewAnimation animation = brls::ViewAnimation::FADE) override
    {
        // `done` deletes this page.
        brls::View::hide([done = std::move(done), animated] { animated ? later(done) : done(); }, animated, animation);
        showing_ = false;
    }
    /// borealis calls this while the page before still fades out, and that would lose its button hints
    /// at once. So it waits until this page shows.
    void willAppear(bool reset = false) override
    {
        waiting_ = !showing_;
        reset_ = reset;
        if (!waiting_)
            Page::willAppear(reset);
    }
    void frame(brls::FrameContext* ctx) override
    {
        const float shown = this->alpha;
        if (shown <= 0 || shown >= 1) { // Also when it does not show: it gets its layout there.
            Page::frame(ctx);
            return;
        }
        this->alpha = 1;
        nvgSave(ctx->vg);
        nvgGlobalAlpha(ctx->vg, shown);
        Page::frame(ctx);
        nvgRestore(ctx->vg);
        this->alpha = shown;
    }

protected:
    /// In milliseconds, for each of the two pages, which come one after the other.
    unsigned getShowAnimationDuration(brls::ViewAnimation) override { return 140; }

private:
    bool showing_ = false, waiting_ = false, reset_ = false;
};

/// A page with YADT's icon. If nothing on it can have the focus, it has that itself. Otherwise, when another page
/// on top of it closes, borealis would give the focus to a row of a page further below.
class Page : public Even<brls::AppletFrame> {
public:
    Page() : Even(true, true) { setIcon("romfs:/gui_icon.png"); }
    brls::View* getDefaultFocus() override
    {
        brls::View* inside = brls::AppletFrame::getDefaultFocus();
        return inside ? inside : this;
    }
    void onFocusGained() override // Without the frame that a row gets.
    {
        focused = true;
        focusEvent.fire(this);
    }
    void playClickAnimation() override {}
};

/// Shows a page in a window over what is there now. Looks like borealis' PopupFrame.
void openWindow(brls::AppletFrame* page, const std::string& title, const std::string& left, const std::string& right);

} // namespace yadt::ui
