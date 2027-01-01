// SPDX-License-Identifier: GPL-3.0-or-later
#include "picture_view.hpp"

#include "../core/browse.hpp"
#include "../core/log.hpp"
#include "app.hpp"
#include "progress_page.hpp"

#include <cmath>
#include <glad/glad.h>
#define NANOVG_GL3
#include <nanovg/nanovg_gl.h>

namespace yadt::ui {

namespace {

/// Larger ones are shown with half the pixels, or a quarter. What is saved has all of them.
constexpr u32 MostShown = 4096;
constexpr float MostZoom = 32;

/// Every two by two pixels become one.
Picture halved(const Picture& from)
{
    Picture to;
    to.width = std::max(1u, from.width / 2);
    to.height = std::max(1u, from.height / 2);
    to.pixels.resize(std::size_t(to.width) * to.height * 4);
    for (u32 y = 0; y < to.height; y++) {
        const u8* above = &from.pixels[std::size_t(std::min(y * 2, from.height - 1)) * from.width * 4];
        const u8* below = &from.pixels[std::size_t(std::min(y * 2 + 1, from.height - 1)) * from.width * 4];
        u8* out = &to.pixels[std::size_t(y) * to.width * 4];
        for (u32 x = 0; x < to.width; x++) {
            const std::size_t left = std::min(x * 2, from.width - 1) * 4, right = std::min(x * 2 + 1, from.width - 1) * 4;
            for (int c = 0; c < 4; c++)
                *out++ = (above[left + c] + above[right + c] + below[left + c] + below[right + c] + 2) / 4;
        }
    }
    return to;
}

/// "Body (3 of 6)"
std::string nameOf(const Look& look, std::size_t texture, u32 layer)
{
    if (look.kind != Look::Kind::Textures)
        return look.content->name();
    const Texture& one = look.textures[texture];
    return one.name + (one.pictures() > 1 ? " (" + std::to_string(layer + 1) + " of " + std::to_string(one.pictures()) + ")" : "");
}

} // namespace

PictureView::PictureView(ContentPage& page, std::shared_ptr<const Look> look, std::size_t first, Place place)
    : page_(page), place_(std::move(place))
{
    wanted_.file = place_.index;
    for (std::size_t i = 0; i < first && i < look->textures.size(); i++)
        wanted_.item += look->textures[i].pictures();
    const bool several = itemsOf(*look) > 1 || (place_.around && (neighbour(*place_.around, place_.index, true) || neighbour(*place_.around, place_.index, false)));
    shown_.look = std::move(look);
    shown_.target.file = place_.index;
    shown_.target.item = Target::Last;
    auto& frame = page.frame();
    if (several) {
        frame.registerAction("Previous", brls::Key::L, [this] {
            step(false);
            return true;
        });
        frame.registerAction("Next", brls::Key::R, [this] {
            step(true);
            return true;
        });
    }
    frame.registerAction("Zoom", brls::Key::A, [this] {
        if (whole_ && any_) {
            whole_ = false;
            scale_ = std::max(1 / brls::Application::windowScale, wholeScale() * 2);
            limit();
        } else
            fit();
        return true;
    });
    frame.registerAction("Colors", brls::Key::Y, [this] {
        show_ = static_cast<Show>((static_cast<int>(show_) + 1) % 6);
        forced_ = false;
        changed_ = true;
        return true;
    });
    frame.registerAction("Save", brls::Key::X, [this] {
        save();
        return true;
    });
    start();
    // Most are there in no time, and then the page comes up with the picture on it.
    for (int i = 0; i < 15 && !ready_; i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

PictureView::~PictureView()
{
    job_.cancel = true;
    if (thread_.joinable())
        thread_.join();
    NVGcontext* vg = brls::Application::getNVGContext();
    for (const int image : { image_, board_ })
        if (image)
            nvgDeleteImage(vg, image);
}

bool PictureView::stopped()
{
    closing_ = true;
    job_.cancel = true;
    return ready_;
}

std::size_t PictureView::itemsOf(const Look& look)
{
    if (look.kind == Look::Kind::Picture)
        return 1;
    std::size_t count = 0;
    for (const auto& texture : look.textures)
        count += texture.pictures();
    return count;
}

std::pair<std::size_t, u32> PictureView::placeOf(const Look& look, std::size_t item)
{
    for (std::size_t i = 0; i < look.textures.size(); i++) {
        if (item < look.textures[i].pictures())
            return { i, static_cast<u32>(item) };
        item -= look.textures[i].pictures();
    }
    return { 0, 0 };
}

void PictureView::load(Loaded& result, const Place& place, const Job& job)
{
    if (!result.look) {
        const NodePtr& file = place.around->at(result.target.file);
        auto look = std::make_shared<Look>(lookInto(file, place.above, job));
        if (look->kind != Look::Kind::Textures && look->kind != Look::Kind::Picture)
            throw Error("There is no picture in this file. " + look->about);
        result.look = std::move(look);
    }
    const std::size_t count = itemsOf(*result.look);
    result.target.item = std::min(result.target.item, count - 1);
    if (result.look->kind == Look::Kind::Picture)
        result.picture = readPicture(result.look->content->readAll(0x10000000));
    else {
        const auto at = placeOf(*result.look, result.target.item);
        result.picture = pictureOf(result.look->textures[at.first], at.second, job);
    }
    result.width = result.picture.width;
    result.height = result.picture.height;
    result.invisible = true;
    for (std::size_t i = 3; i < result.picture.pixels.size() && result.invisible; i += 4)
        result.invisible = !result.picture.pixels[i];
    while (result.picture.width > MostShown || result.picture.height > MostShown) {
        job.check();
        result.picture = halved(result.picture);
    }
}

void PictureView::start()
{
    if (thread_.joinable())
        thread_.join(); // It is done; that is what `ready_` says.
    ready_ = false;
    job_.cancel = false;
    started_ = clockTime();
    loading_ = Loaded();
    loading_.target = wanted_;
    if (wanted_.file == shown_.target.file)
        loading_.look = shown_.look;
    thread_ = std::thread([this] {
        try {
            load(loading_, place_, job_);
        } catch (const Cancelled&) {
        } catch (const std::bad_alloc&) {
            loading_.error = "The console does not have enough memory for this picture";
        } catch (const std::exception& error) {
            loading_.error = error.what();
        }
        if (!loading_.error.empty())
            logLine("Picture: " + loading_.error);
        ready_ = true;
    });
}

/// Takes what the thread has loaded, or has it load something else that is wanted by now.
void PictureView::finish(NVGcontext* vg)
{
    if (!ready_ || !thread_.joinable() || closing_)
        return;
    if (job_.cancel)
        return start();
    thread_.join();
    const u32 width = shown_.width, height = shown_.height;
    const bool same = any_ && whole_ == false && loading_.width == width && loading_.height == height;
    shown_ = std::move(loading_);
    wanted_ = shown_.target;
    any_ = false;
    if (image_)
        nvgDeleteImage(vg, image_);
    image_ = 0;
    if (shown_.error.empty()) {
        image_ = nvgCreateImageRGBA(vg, shown_.picture.width, shown_.picture.height, NVG_IMAGE_GENERATE_MIPMAPS, shown_.picture.pixels.data());
        any_ = image_ != 0;
        if (!any_)
            shown_.error = "The graphics chip does not take this picture";
        if (forced_)
            show_ = Show::All;
        forced_ = shown_.invisible && show_ == Show::All;
        if (forced_)
            show_ = Show::Opaque; // Games keep other things in there. Nothing at all would be confusing.
    }
    shown_.picture = {}; // The graphics chip has it now.
    changed_ = true;
    if (!same)
        fit();
}

bool PictureView::nextTo(Target& target, bool forward) const
{
    // How many a file has is known once it is open. Until then, the next one is in the next file.
    const bool known = target.file == shown_.target.file && shown_.look;
    if (known && forward && target.item + 1 < itemsOf(*shown_.look)) {
        target.item++;
        return true;
    }
    if (known && !forward && target.item) {
        target.item--;
        return true;
    }
    if (!place_.around)
        return false;
    const auto next = neighbour(*place_.around, target.file, forward);
    if (!next)
        return false;
    target.file = *next;
    target.item = forward ? 0 : Target::Last;
    return true;
}

void PictureView::step(bool forward)
{
    if (closing_ || !nextTo(wanted_, forward))
        return;
    if (thread_.joinable())
        job_.cancel = true; // finish() goes on from there.
    else
        start();
}

void PictureView::save()
{
    if (!shown_.look)
        return showDialog("There is no picture to save.");
    const Look& look = *shown_.look;
    if (look.kind == Look::Kind::Picture)
        return savePicked(look.content, place_.path);
    const auto at = placeOf(look, shown_.target.item == Target::Last ? 0 : shown_.target.item);
    const Texture texture = look.textures[at.first];
    std::string name = texture.name;
    if (texture.pictures() > 1)
        name += " " + std::to_string(at.second + 1);
    Path folder = place_.path;
    if (place_.around)
        folder.push_back(place_.around->at(shown_.target.file)->name() + " textures");
    saveToCard("Save " + name, folderForPicked(folder), [texture, name, layer = at.second](Job& job) {
        job.say(name);
        return Node::data(name + ".png", pngOf(pictureOf(texture, layer, job)));
    });
}

float PictureView::wholeScale() const
{
    if (!shown_.width || !shown_.height)
        return 1;
    constexpr float Margin = 24;
    return std::min({ std::max(width - Margin, 1.0f) / shown_.width, std::max(height - Margin, 1.0f) / shown_.height, 16.0f });
}

void PictureView::fit()
{
    whole_ = true;
    scale_ = wholeScale();
    middle_ = { shown_.width / 2.0f, shown_.height / 2.0f };
}

/// Keeps the picture on the page, and in the middle as long as it is smaller.
void PictureView::limit()
{
    const float most = std::max(MostZoom / brls::Application::windowScale, wholeScale());
    scale_ = std::min(std::max(scale_, std::min(wholeScale(), 1 / brls::Application::windowScale)), most);
    const auto keep = [this](float at, float size, float room) {
        const float half = room / 2 / scale_;
        return size <= 2 * half ? size / 2 : std::min(std::max(at, half), size - half);
    };
    middle_ = { keep(middle_.x, shown_.width, width), keep(middle_.y, shown_.height, height) };
}

void PictureView::zoomBy(float factor, Point at)
{
    if (!any_ || factor == 1)
        return;
    whole_ = false;
    const Point from = { at.x - x - width / 2.0f, at.y - y - height / 2.0f };
    const Point there = { middle_.x + from.x / scale_, middle_.y + from.y / scale_ };
    scale_ *= factor;
    limit();
    middle_ = { there.x - from.x / scale_, there.y - from.y / scale_ };
    limit();
}

void PictureView::moveBy(float byX, float byY)
{
    middle_.x += byX / scale_;
    middle_.y += byY / scale_;
    limit();
}

void PictureView::touched(Point at, Point moved, float zoom)
{
    if (!any_)
        return;
    zoomBy(zoom, at);
    moveBy(-moved.x, -moved.y);
}

/// The sticks and the D-pad move it, ZL and ZR zoom. borealis knows neither how far a stick is nor those two.
void PictureView::readSticks()
{
    const double now = clockTime();
    const float passed = static_cast<float>(std::min(now - lastRound_, 0.1));
    lastRound_ = now;
    GLFWgamepadstate state;
    if (!any_ || !glfwGetGamepadState(GLFW_JOYSTICK_1, &state))
        return;
    const auto stick = [&state](int axis) { return std::fabs(state.axes[axis]) < 0.2f ? 0 : state.axes[axis]; };
    const auto pressed = [&state](int button) { return state.buttons[button] == GLFW_PRESS ? 1.0f : 0.0f; };
    const float right = stick(GLFW_GAMEPAD_AXIS_LEFT_X) + stick(GLFW_GAMEPAD_AXIS_RIGHT_X) + pressed(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT) - pressed(GLFW_GAMEPAD_BUTTON_DPAD_LEFT);
    const float down = stick(GLFW_GAMEPAD_AXIS_LEFT_Y) + stick(GLFW_GAMEPAD_AXIS_RIGHT_Y) + pressed(GLFW_GAMEPAD_BUTTON_DPAD_DOWN) - pressed(GLFW_GAMEPAD_BUTTON_DPAD_UP);
    const float in = (state.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] > 0.5f) - (state.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] > 0.5f);
    constexpr float Speed = 900, ZoomSpeed = 1.8f;
    if (right || down)
        moveBy(right * Speed * passed, down * Speed * passed);
    if (in)
        zoomBy(std::exp(in * ZoomSpeed * passed), { x + width / 2.0f, y + height / 2.0f });
}

void PictureView::tell()
{
    static const char* const shows[] = { "", "opaque", "red", "green", "blue", "alpha" };
    const auto items = shown_.look ? itemsOf(*shown_.look) : 0;
    const bool opening = shown_.target.item == Target::Last; // Nothing was loaded yet.
    std::string title = shown_.look && items ? "" : place_.around->at(shown_.target.file)->name(), about, footer;
    if (shown_.look && items) {
        const auto at = placeOf(*shown_.look, opening ? wanted_.item : shown_.target.item);
        title = nameOf(*shown_.look, at.first, at.second);
        if (shown_.look->kind == Look::Kind::Textures)
            about = yadt::describe(shown_.look->textures[at.first]);
        else if (shown_.width)
            about = std::to_string(shown_.width) + " x " + std::to_string(shown_.height);
    }
    if (any_) {
        footer = "\uE0E6 \uE0E7  " + std::to_string(std::lround(scale_ * brls::Application::windowScale * 100)) + " %";
        if (show_ != Show::All)
            footer += std::string(", ") + shows[static_cast<int>(show_)];
    }
    const std::string all = title + "\n" + about + "\n" + footer;
    if (all == told_)
        return;
    told_ = all;
    page_.describe(title, about, footer.empty() ? " " : footer);
}

void PictureView::layout(NVGcontext*, brls::Style*, brls::FontStash*)
{
    // The page leaves some room on both sides. A picture can use that.
    if (hasParent()) {
        x = getParent()->getX();
        width = getParent()->getWidth();
    }
    if (whole_)
        fit();
}

void PictureView::drawPicture(NVGcontext* vg, brls::FrameContext*)
{
    // Single pixels are to be seen when it is large, and nothing flickers when it is small.
    const bool sharp = scale_ * brls::Application::windowScale * shown_.width >= 2.0f * shown_.width;
    if (changed_ || sharp != sharp_) {
        sharp_ = sharp;
        changed_ = false;
        static const GLint from[6][4] = { { GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA }, { GL_RED, GL_GREEN, GL_BLUE, GL_ONE }, { GL_RED, GL_RED, GL_RED, GL_ONE },
            { GL_GREEN, GL_GREEN, GL_GREEN, GL_ONE }, { GL_BLUE, GL_BLUE, GL_BLUE, GL_ONE }, { GL_ALPHA, GL_ALPHA, GL_ALPHA, GL_ONE } };
        glBindTexture(GL_TEXTURE_2D, nvglImageHandleGL3(vg, image_));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, sharp ? GL_NEAREST : GL_LINEAR);
        glTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_RGBA, from[static_cast<int>(show_)]);
        glBindTexture(GL_TEXTURE_2D, 0); // As NanoVG leaves it.
    }
    if (!board_) {
        const u8 light = 0x99, dark = 0x77;
        const u8 pixels[16] = { light, light, light, 255, dark, dark, dark, 255, dark, dark, dark, 255, light, light, light, 255 };
        board_ = nvgCreateImageRGBA(vg, 2, 2, NVG_IMAGE_REPEATX | NVG_IMAGE_REPEATY | NVG_IMAGE_NEAREST, pixels);
    }
    const float left = x + width / 2.0f - middle_.x * scale_, top = y + height / 2.0f - middle_.y * scale_;
    const float wide = shown_.width * scale_, high = shown_.height * scale_;
    const float x0 = std::max<float>(left, x), y0 = std::max<float>(top, y);
    const float x1 = std::min<float>(left + wide, x + width), y1 = std::min<float>(top + high, y + height);
    for (const NVGpaint& paint : { nvgImagePattern(vg, x, y, 24, 24, 0, board_, 1), nvgImagePattern(vg, left, top, wide, high, 0, image_, 1) }) {
        nvgBeginPath(vg);
        nvgRect(vg, x0, y0, x1 - x0, y1 - y0);
        nvgFillPaint(vg, paint);
        nvgFill(vg);
    }
}

void PictureView::draw(NVGcontext* vg, int, int, unsigned, unsigned, brls::Style* style, brls::FrameContext* ctx)
{
    finish(vg);
    readSticks();
    tell();
    std::string text;
    if (any_)
        drawPicture(vg, ctx);
    if (!ready_ && clockTime() - started_ > 0.3)
        text = closing_ ? "Stopping" : "Opening";
    else if (!shown_.error.empty())
        text = "This picture cannot be shown.\n\n" + shown_.error;
    if (text.empty())
        return;
    nvgFontSize(vg, style->Label.regularFontSize);
    nvgFontFaceId(vg, ctx->fontStash->regular);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
    nvgTextLineHeight(vg, 1.5f);
    const float room = width - 240.0f;
    float bounds[4];
    nvgTextBoxBounds(vg, x + 120, 0, room, text.c_str(), nullptr, bounds);
    const float high = bounds[3] - bounds[1], top = y + (height - high) / 2;
    if (any_) { // To be read on any picture.
        nvgBeginPath(vg);
        nvgFillColor(vg, a(ctx->theme->backgroundColorRGB));
        nvgRoundedRect(vg, bounds[0] - 30, top - 20, bounds[2] - bounds[0] + 60, high + 40, 8);
        nvgFill(vg);
    }
    nvgFillColor(vg, a(ctx->theme->textColor));
    nvgTextBox(vg, x + 120, top, room, text.c_str(), nullptr);
}

} // namespace yadt::ui
