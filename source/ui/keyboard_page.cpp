// SPDX-License-Identifier: GPL-3.0-or-later
#include "keyboard_page.hpp"

#include "../core/link.hpp"
#include "app.hpp"
#include "progress_page.hpp"
#include "touch.hpp"

#include <algorithm>
#include <cmath>

namespace yadt::ui {

namespace {

constexpr int Columns = 10;
const char* const Small[] = { "1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm./_", ":?=&%+~,@#" };
const char* const Large[] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM./_", ";!'()*$\"[]" };

struct KeyCap {
    enum class What { Type, Capitals, Left, Right, Delete, Done };
    What what;
    std::string text, large; ///< Typed, or shown.
    float from, width;       ///< In columns.
};

/// How text breaks into lines, at any letter: links have no spaces.
struct Lines {
    std::vector<std::pair<std::size_t, std::size_t>> parts; ///< First byte, and the one behind the last.
    std::size_t with(std::size_t cursor) const
    {
        std::size_t line = 0;
        while (line + 1 < parts.size() && parts[line + 1].first <= cursor)
            line++;
        return line;
    }
};

std::size_t after(const std::string& text, std::size_t at)
{
    for (at++; at < text.size() && (static_cast<unsigned char>(text[at]) & 0xc0) == 0x80; at++)
        ;
    return std::min(at, text.size());
}

std::size_t before(const std::string& text, std::size_t at)
{
    while (at && (static_cast<unsigned char>(text[--at]) & 0xc0) == 0x80)
        ;
    return at;
}

class Keyboard : public brls::View, public Touchable {
public:
    Keyboard(std::string text, Typing kind, std::function<void()> done) : done_(std::move(done)), text_(std::move(text)), cursor_(text_.size()), most_(kind == Typing::Link ? 2000 : 100)
    {
        for (int row = 0; row < 5; row++) {
            rows_.emplace_back();
            for (int i = 0; i < Columns; i++)
                rows_.back().push_back({ KeyCap::What::Type, std::string(1, Small[row][i]), std::string(1, Large[row][i]), static_cast<float>(i), 1 });
        }
        rows_.emplace_back();
        float from = 0;
        const auto add = [&](KeyCap::What what, const std::string& text, float width) {
            rows_.back().push_back({ what, text, text, from, width });
            from += width;
        };
        if (kind == Typing::Link) {
            add(KeyCap::What::Type, "https://", 1.4f);
            add(KeyCap::What::Type, "github.com/", 1.7f);
            add(KeyCap::What::Type, ".com/", 1);
        } else
            add(KeyCap::What::Type, " ", 4.1f);
        add(KeyCap::What::Capitals, "Aa", 1);
        add(KeyCap::What::Left, "<", 0.8f);
        add(KeyCap::What::Right, ">", 0.8f);
        add(KeyCap::What::Delete, "Delete", 1.6f);
        add(KeyCap::What::Done, "Done", 1.7f);

        const auto on = [this](const std::string& hint, brls::Key key, std::function<void()> run, bool hidden = false) {
            registerAction(hint, key, [run = std::move(run)] {
                run();
                return true;
            }, hidden);
        };
        on("Type", brls::Key::A, [this] { press(rows_[row_][column_]); });
        on("Delete", brls::Key::X, [this] { erase(); });
        on("Capitals", brls::Key::Y, [this] { large_ = !large_; });
        on("", brls::Key::L, [this] { moveCursor(false); }, true);
        on("", brls::Key::R, [this] { moveCursor(true); }, true);
        on("", brls::Key::DUP, [this] { move(-1, 0); }, true);
        on("", brls::Key::DDOWN, [this] { move(1, 0); }, true);
        on("", brls::Key::DLEFT, [this] { move(0, -1); }, true);
        on("", brls::Key::DRIGHT, [this] { move(0, 1); }, true);
    }

    const std::string& text() const { return text_; }

    brls::View* getDefaultFocus() override { return this; }
    void onFocusGained() override // The key has a frame, and not all of them together.
    {
        focused = true;
        focusEvent.fire(this);
    }
    void playClickAnimation() override {}

    void touchBegins(Point at) override
    {
        touched_ = nullptr;
        if (at.y < y + KeysTop) {
            putCursor(at);
            return;
        }
        for (std::size_t row = 0; row < rows_.size(); row++)
            for (std::size_t i = 0; i < rows_[row].size(); i++) {
                const Box box = boxOf(row, rows_[row][i]);
                // The gaps between them count as well.
                if (at.x < box.x - Gap / 2 || at.x >= box.x + box.width + Gap / 2 || at.y < box.y - Gap / 2 || at.y >= box.y + box.height + Gap / 2)
                    continue;
                row_ = row;
                column_ = i;
                touched_ = &rows_[row][i];
                hold_.begin(clockTime());
                press(*touched_); // May close the page, so it is the last thing.
                return;
            }
    }
    void touched(Point, Point, float) override
    {
        const auto repeats = [](KeyCap::What what) { return what == KeyCap::What::Delete || what == KeyCap::What::Left || what == KeyCap::What::Right; };
        if (touched_ && repeats(touched_->what) && hold_.again(clockTime()))
            press(*touched_);
    }
    void touchEnds() override { touched_ = nullptr; }

    void draw(NVGcontext* vg, int, int, unsigned, unsigned, brls::Style*, brls::FrameContext* ctx) override
    {
        readHeldButtons();
        nvgFontFaceId(vg, ctx->fontStash->regular);
        drawText(vg, ctx->theme);
        for (std::size_t row = 0; row < rows_.size(); row++)
            for (std::size_t i = 0; i < rows_[row].size(); i++)
                drawKey(vg, ctx->theme, rows_[row][i], boxOf(row, rows_[row][i]), row == row_ && i == column_);
    }

private:
    static constexpr float Side = 90, Gap = 8, TextTop = 20, LineHeight = 34, Padding = 14, TextSize = 24;
    static constexpr int ShownLines = 3;
    static constexpr float KeysTop = TextTop + ShownLines * LineHeight + 2 * Padding + 14;
    struct Box {
        float x, y, width, height;
    };
    /// Something that happens again and again while a button is held.
    struct Hold {
        double next = 0;
        void begin(double now) { next = now + 0.4; }
        bool again(double now)
        {
            if (now < next)
                return false;
            next = now + 0.06;
            return true;
        }
    };

    Box boxOf(std::size_t row, const KeyCap& key) const
    {
        const float column = (width - 2 * Side + Gap) / Columns, height = (this->height - KeysTop - 12 + Gap) / rows_.size();
        return { x + Side + key.from * column, y + KeysTop + row * height, key.width * column - Gap, height - Gap };
    }

    void press(const KeyCap& key)
    {
        switch (key.what) {
            case KeyCap::What::Type: type(large_ ? key.large : key.text); break;
            case KeyCap::What::Capitals: large_ = !large_; break;
            case KeyCap::What::Left: moveCursor(false); break;
            case KeyCap::What::Right: moveCursor(true); break;
            case KeyCap::What::Delete: erase(); break;
            case KeyCap::What::Done: done_(); break;
        }
    }
    void type(const std::string& more)
    {
        if (text_.size() + more.size() > most_)
            return;
        text_.insert(cursor_, more);
        cursor_ += more.size();
        changed();
    }
    void erase()
    {
        const std::size_t from = before(text_, cursor_);
        text_.erase(from, cursor_ - from);
        cursor_ = from;
        changed();
    }
    void moveCursor(bool right)
    {
        cursor_ = right ? after(text_, cursor_) : before(text_, cursor_);
        blink_ = clockTime();
    }
    void changed()
    {
        lines_.parts.clear();
        blink_ = clockTime();
    }

    /// To the next key, and around at the edges.
    void move(int down, int right)
    {
        if (right) {
            column_ = (column_ + rows_[row_].size() + right) % rows_[row_].size();
            return;
        }
        const KeyCap& from = rows_[row_][column_];
        const float middle = from.from + from.width / 2;
        row_ = (row_ + rows_.size() + down) % rows_.size();
        column_ = 0;
        for (std::size_t i = 0; i < rows_[row_].size(); i++)
            if (rows_[row_][i].from + 0.001f < middle)
                column_ = i;
    }

    /// borealis repeats a button only if another view has the focus by then.
    void readHeldButtons()
    {
        GLFWgamepadstate state;
        if (!glfwGetGamepadState(GLFW_JOYSTICK_1, &state))
            return;
        const auto pressed = [&state](int button, int axis = -1, int sign = 0) {
            return state.buttons[button] == GLFW_PRESS || (axis >= 0 && (state.axes[axis] * sign > 0.5f || state.axes[axis + 2] * sign > 0.5f));
        };
        const bool held[] = {
            pressed(GLFW_GAMEPAD_BUTTON_DPAD_UP, GLFW_GAMEPAD_AXIS_LEFT_Y, -1), pressed(GLFW_GAMEPAD_BUTTON_DPAD_DOWN, GLFW_GAMEPAD_AXIS_LEFT_Y, 1),
            pressed(GLFW_GAMEPAD_BUTTON_DPAD_LEFT, GLFW_GAMEPAD_AXIS_LEFT_X, -1), pressed(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT, GLFW_GAMEPAD_AXIS_LEFT_X, 1),
            pressed(GLFW_GAMEPAD_BUTTON_X), pressed(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER), pressed(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER),
        };
        const double now = clockTime();
        int button = -1;
        for (int i = 0; i < 7; i++)
            if (held[i])
                button = i;
        if (button != held_) {
            held_ = button;
            buttonHold_.begin(now);
            return; // The first time it is an action.
        }
        if (button < 0 || !buttonHold_.again(now))
            return;
        switch (button) {
            case 0: move(-1, 0); break;
            case 1: move(1, 0); break;
            case 2: move(0, -1); break;
            case 3: move(0, 1); break;
            case 4: erase(); break;
            case 5: moveCursor(false); break;
            case 6: moveCursor(true); break;
        }
    }

    float widthOf(NVGcontext* vg, std::size_t from, std::size_t to) const
    {
        return to > from ? nvgTextBounds(vg, 0, 0, text_.data() + from, text_.data() + to, nullptr) : 0;
    }
    void breakLines(NVGcontext* vg)
    {
        lines_.parts.clear();
        edges_.clear();
        const float room = width - 2 * Side - 2 * Padding - 4;
        std::size_t start = 0;
        float right = 0;
        for (std::size_t at = 0; at < text_.size();) {
            const std::size_t next = after(text_, at);
            const float wide = widthOf(vg, at, next);
            if (right + wide > room && at > start) {
                lines_.parts.emplace_back(start, at);
                start = at;
                right = 0;
            }
            right += wide;
            at = next;
        }
        lines_.parts.emplace_back(start, text_.size());
        for (const auto& line : lines_.parts) {
            edges_.emplace_back();
            for (std::size_t at = line.first;; at = after(text_, at)) {
                edges_.back().emplace_back(at, widthOf(vg, line.first, at));
                if (at >= line.second)
                    break;
            }
        }
    }
    std::size_t firstLine() const
    {
        const std::size_t line = lines_.with(cursor_);
        return line < ShownLines ? 0 : line - ShownLines + 1;
    }
    void putCursor(Point at)
    {
        if (edges_.empty())
            return;
        const std::size_t line = std::min<std::size_t>(firstLine() + static_cast<std::size_t>(std::max(0.0f, (at.y - y - TextTop - Padding) / LineHeight)), edges_.size() - 1);
        const float right = at.x - x - Side - Padding;
        cursor_ = edges_[line].front().first;
        float best = 1e9f;
        for (const auto& edge : edges_[line])
            if (std::fabs(edge.second - right) < best) {
                best = std::fabs(edge.second - right);
                cursor_ = edge.first;
            }
        blink_ = clockTime();
    }

    void drawText(NVGcontext* vg, const brls::Theme* theme)
    {
        const Box box = { x + Side, y + TextTop, width - 2 * Side - Gap + Gap, ShownLines * LineHeight + 2 * Padding };
        nvgBeginPath(vg);
        nvgRoundedRect(vg, box.x + 1, box.y + 1, box.width - 2, box.height - 2, 6);
        nvgStrokeWidth(vg, 2);
        nvgStrokeColor(vg, a(theme->separatorColor));
        nvgStroke(vg);

        nvgFontSize(vg, TextSize);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        if (lines_.parts.empty())
            breakLines(vg);
        const std::size_t first = firstLine(), cursorLine = lines_.with(cursor_);
        for (std::size_t i = first; i < lines_.parts.size() && i < first + ShownLines; i++) {
            const auto& line = lines_.parts[i];
            const float middle = box.y + Padding + (i - first + 0.5f) * LineHeight;
            nvgFillColor(vg, a(theme->textColor));
            if (line.second > line.first)
                nvgText(vg, box.x + Padding, middle, text_.data() + line.first, text_.data() + line.second);
            if (i == cursorLine && std::fmod(clockTime() - blink_, 1.0) < 0.6) {
                nvgBeginPath(vg);
                nvgRect(vg, box.x + Padding + widthOf(vg, line.first, cursor_), middle - 15, 2, 30);
                nvgFillColor(vg, a(theme->listItemValueColor));
                nvgFill(vg);
            }
        }
    }

    void drawKey(NVGcontext* vg, const brls::Theme* theme, const KeyCap& key, const Box& box, bool selected)
    {
        const bool types = key.what == KeyCap::What::Type, on = key.what == KeyCap::What::Capitals && large_;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, box.x, box.y, box.width, box.height, 6);
        nvgFillColor(vg, a(selected ? theme->listItemValueColor : theme->buttonRegularBackgroundColor));
        nvgFill(vg);
        if (on && !selected) {
            nvgStrokeWidth(vg, 2);
            nvgStrokeColor(vg, a(theme->listItemValueColor));
            nvgStroke(vg);
        }
        const std::string& text = large_ ? key.large : key.text;
        nvgFontSize(vg, text.size() > 1 ? 20 : 26);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, a(selected ? theme->backgroundColorRGB : types ? theme->buttonRegularTextColor : theme->listItemValueColor));
        nvgText(vg, box.x + box.width / 2, box.y + box.height / 2, text == " " ? "Space" : text.c_str(), nullptr);
    }

    std::function<void()> done_;
    std::string text_;
    std::size_t cursor_, most_; ///< In bytes.
    std::vector<std::vector<KeyCap>> rows_;
    std::size_t row_ = 1, column_ = 0;
    bool large_ = false;
    Lines lines_;
    std::vector<std::vector<std::pair<std::size_t, float>>> edges_; ///< Where the cursor can be in each line.
    double blink_ = 0;
    const KeyCap* touched_ = nullptr;
    Hold hold_, buttonHold_;
    int held_ = -1;
};

class KeyboardPage : public Page {
public:
    KeyboardPage(const std::string& title, const std::string& text, Typing kind, std::function<void(const std::string&)> done) : kind_(kind), done_(std::move(done))
    {
        setTitle(title);
        keyboard_ = new Keyboard(text, kind, [this] { finish(); });
        setContentView(keyboard_);
        setFooterText("\uE0E4 \uE0E5  Move the cursor");
    }
    void finish()
    {
        if (finished_)
            return;
        const std::string text = keyboard_->text();
        if (kind_ == Typing::Link) {
            try {
                readLink(text);
            } catch (const Error& error) {
                showDialog(error.what());
                return;
            }
        }
        finished_ = true;
        brls::Application::popView(brls::ViewAnimation::FADE, [done = done_, text] { done(text); });
    }
private:
    const Typing kind_;
    std::function<void(const std::string&)> done_;
    Keyboard* keyboard_;
    bool finished_ = false;
};

} // namespace

void typeText(const std::string& title, const std::string& text, Typing kind, std::function<void(const std::string&)> done)
{
    auto* page = new KeyboardPage(title, text, kind, std::move(done));
    openPage(page);
    page->registerAction("Done", brls::Key::PLUS, [page] {
        page->finish();
        return true;
    });
    page->rebuildHints();
}

} // namespace yadt::ui
