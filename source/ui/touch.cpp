// SPDX-License-Identifier: GPL-3.0-or-later
#include "touch.hpp"

#include "../core/log.hpp"

#include <borealis.hpp>
#include <cmath>
#include <switch.h>

namespace yadt::ui {

namespace {

// borealis keeps private what lies inside its views. An explicit instantiation may name private
// members, so this hands out pointers to them without changing borealis.
template <typename Tag, typename Tag::Type Member>
struct Reveal {
    friend typename Tag::Type reveal(Tag) { return Member; }
};
#define REVEAL(Name, Kind, Member) \
    struct Name { \
        using Type = Kind; \
        friend Type reveal(Name); \
    }; \
    template struct Reveal<Name, Member>
REVEAL(ViewStack, std::vector<brls::View*>*, &brls::Application::viewStack);
REVEAL(Blocked, unsigned*, &brls::Application::blockInputsTokens);
REVEAL(FrameContent, brls::View* brls::AppletFrame::*, &brls::AppletFrame::contentView);
REVEAL(FrameHint, brls::Hint* brls::AppletFrame::*, &brls::AppletFrame::hint);
REVEAL(PopupContent, brls::AppletFrame* brls::PopupFrame::*, &brls::PopupFrame::contentView);
REVEAL(DialogButtons, brls::BoxLayout* brls::Dialog::*, &brls::Dialog::verticalButtonsLayout);
REVEAL(Scrolled, float brls::ScrollView::*, &brls::ScrollView::scrollY);
using ScrollTo = void (brls::ScrollView::*)(bool, float);
REVEAL(StartScrolling, ScrollTo, &brls::ScrollView::startScrolling);
#undef REVEAL

/// What is under a finger.
struct Found {
    brls::View* target = nullptr; ///< What can have the focus.
    brls::ScrollView* scroll = nullptr;
    Touchable* own = nullptr; ///< What takes the finger itself.
    int button = -1; ///< Of the hint at the bottom of the screen.
    bool operator==(const Found& other) const { return target == other.target && scroll == other.scroll && own == other.own && button == other.button; }
};

bool holds(brls::View* view, Point at)
{
    return at.x >= view->getX() && at.x < view->getX() + static_cast<int>(view->getWidth()) && at.y >= view->getY()
        && at.y < view->getY() + static_cast<int>(view->getHeight());
}

std::vector<brls::View*> viewsIn(brls::View* view)
{
    if (auto* box = dynamic_cast<brls::BoxLayout*>(view)) {
        std::vector<brls::View*> views;
        for (std::size_t i = 0; i < box->getViewsCount(); i++)
            views.push_back(box->getChild(i));
        return views;
    }
    if (auto* scroll = dynamic_cast<brls::ScrollView*>(view))
        return { scroll->getContentView() };
    if (auto* frame = dynamic_cast<brls::AppletFrame*>(view))
        return { frame->*reveal(FrameContent()), frame->*reveal(FrameHint()) };
    if (auto* popup = dynamic_cast<brls::PopupFrame*>(view))
        return { popup->*reveal(PopupContent()) };
    if (auto* dialog = dynamic_cast<brls::Dialog*>(view))
        return { dialog->*reveal(DialogButtons()) };
    return {};
}

/// The button that a hint such as "(B)  Back" stands for.
int buttonOf(const std::string& hint)
{
    static const std::pair<const char*, brls::Key> icons[] = {
        { "\uE0E0", brls::Key::A }, { "\uE0E1", brls::Key::B }, { "\uE0E2", brls::Key::X }, { "\uE0E3", brls::Key::Y },
        { "\uE0E4", brls::Key::L }, { "\uE0E5", brls::Key::R }, { "\uE0EF", brls::Key::PLUS }, { "\uE0F0", brls::Key::MINUS },
    };
    for (const auto& icon : icons)
        if (!hint.compare(0, 3, icon.first))
            return static_cast<int>(icon.second);
    return -1;
}

void find(brls::View* view, Point at, Found& found)
{
    if (!view || view->isHidden())
        return;
    if (dynamic_cast<brls::Hint*>(view)) {
        // The whole height of the bar counts, and the space between two hints.
        constexpr int Around = 14;
        for (auto* child : viewsIn(view)) {
            auto* label = dynamic_cast<brls::Label*>(child);
            if (label && at.y >= view->getY() && at.x >= label->getX() - Around && at.x < label->getX() + static_cast<int>(label->getWidth()) + Around)
                found.button = buttonOf(label->getText());
        }
        return;
    }
    if (auto* scroll = dynamic_cast<brls::ScrollView*>(view)) {
        if (!holds(view, at))
            return; // What is scrolled out of it cannot be touched.
        found.scroll = scroll;
    }
    if (holds(view, at)) {
        if (view->getDefaultFocus() == view && !dynamic_cast<brls::AppletFrame*>(view))
            found.target = view;
        if (auto* own = dynamic_cast<Touchable*>(view))
            found.own = own;
    }
    for (auto* child : viewsIn(view))
        find(child, at, found);
}

brls::View* topView()
{
    const auto& stack = *reveal(ViewStack());
    return stack.empty() ? nullptr : stack.back();
}

Found findAt(Point at)
{
    Found found;
    find(topView(), at, found);
    return found;
}

void scrollBy(brls::ScrollView* view, float distance)
{
    const float whole = view->getContentView() ? view->getContentView()->getHeight() : 0, visible = view->getHeight();
    if (whole <= visible)
        return;
    const float to = std::min(std::max(view->*reveal(Scrolled()) * whole + distance, 0.0f), whole - visible);
    (view->*reveal(StartScrolling()))(false, to / whole);
}

void tap(const Found& found)
{
    if (*reveal(Blocked()))
        return; // While something opens or closes.
    if (found.button >= 0) {
        brls::Application::onGamepadButtonPressed(found.button, false);
        return;
    }
    if (!found.target)
        return;
    if (brls::Application::getCurrentFocus() != found.target) {
        brls::Application::giveFocus(found.target);
        if (found.scroll) { // borealis moves the focus to the middle, away from under the finger.
            brls::menu_animation_ctx_tag tag = reinterpret_cast<uintptr_t>(&(found.scroll->*reveal(Scrolled())));
            brls::menu_animation_kill_by_tag(&tag);
        }
    }
    if (!dynamic_cast<brls::SidebarItem*>(found.target)) // A tab is open as soon as it has the focus.
        brls::Application::onGamepadButtonPressed(GLFW_GAMEPAD_BUTTON_A, false);
}

/// Where the fingers are.
std::vector<Point> readTouch()
{
    static float width = 1280, height = 720; // What the system reports for apps, on any screen so far.
    static bool logged = false;
    HidTouchScreenState state = {};
    if (!hidGetTouchScreenStates(&state, 1) || state.count < 1)
        return {};
    std::vector<Point> fingers;
    for (int i = 0; i < state.count && i < 2; i++) {
        fingers.push_back({ static_cast<float>(state.touches[i].x), static_cast<float>(state.touches[i].y) });
        if (fingers.back().x > width || fingers.back().y > height) {
            width = 1920;
            height = 1080;
            logged = false;
        }
    }
    const float x = fingers[0].x, y = fingers[0].y;
    if (!logged)
        logLine("Touch at " + std::to_string(static_cast<int>(x)) + ", " + std::to_string(static_cast<int>(y)) + " of " + std::to_string(static_cast<int>(width)));
    logged = true;
    for (auto& finger : fingers) {
        finger.x *= brls::Application::contentWidth / width;
        finger.y *= brls::Application::contentHeight / height;
    }
    return fingers;
}

/// What the fingers did since the last round, for a view that wants to know.
void tellOwner(Touchable& owner, const std::vector<Point>& fingers)
{
    static std::size_t count = 0;
    static Point middle;
    static float apart = 0;
    if (fingers.empty()) { // A new touch.
        count = 0;
        return;
    }
    const Point& a = fingers.front();
    const Point& b = fingers.back();
    const Point now = { (a.x + b.x) / 2, (a.y + b.y) / 2 };
    const float distance = std::max(std::hypot(a.x - b.x, a.y - b.y), 20.0f);
    // A finger more or less puts the middle elsewhere, without anything having moved.
    const bool same = count == fingers.size();
    owner.touched(now, same ? Point { now.x - middle.x, now.y - middle.y } : Point(), same && fingers.size() > 1 ? distance / apart : 1);
    count = fingers.size();
    middle = now;
    apart = distance;
}

} // namespace

void handleTouch()
{
    constexpr float Slack = 14; // A finger never keeps completely still.
    static bool touching = false, dragging = false;
    static Point start, last;
    static Found pressed;
    static brls::View* page = nullptr; // Only to compare: it may be gone.
    static brls::View* focus = nullptr;
    static float speed = 0;

    const std::vector<Point> fingers = readTouch();
    const bool touch = !fingers.empty();
    const Point at = touch ? fingers[0] : Point();
    const bool samePage = page && page == topView();
    if (touch && !touching) {
        start = last = at;
        page = topView();
        pressed = findAt(at);
        dragging = false;
        speed = 0;
        if (pressed.own)
            tellOwner(*pressed.own, {});
        if (pressed.own && !*reveal(Blocked()))
            pressed.own->touchBegins(at);
    } else if (touch) {
        if (std::hypot(at.x - start.x, at.y - start.y) > Slack)
            dragging = true;
        // Asks each time whether the list is still there, as buttons work at the same time.
        if (pressed.own && samePage && findAt(start).own == pressed.own)
            tellOwner(*pressed.own, fingers);
        if (dragging && samePage && pressed.scroll && findAt(start).scroll == pressed.scroll) {
            const float distance = last.y - at.y;
            scrollBy(pressed.scroll, distance);
            speed = speed * 0.6f + distance * 0.4f;
        }
        last = at;
    } else if (touching) {
        if (pressed.own && samePage && findAt(start).own == pressed.own)
            pressed.own->touchEnds();
        if (!dragging && !pressed.own && samePage && findAt(start) == pressed)
            tap(pressed);
        focus = brls::Application::getCurrentFocus();
        if (!dragging)
            speed = 0;
    } else if (std::fabs(speed) > 0.5f) { // Rolls on a little.
        if (samePage && pressed.scroll && brls::Application::getCurrentFocus() == focus && findAt(start).scroll == pressed.scroll) {
            scrollBy(pressed.scroll, speed);
            speed *= 0.95f;
        } else
            speed = 0;
    }
    touching = touch;
}

} // namespace yadt::ui
