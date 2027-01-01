// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/look.hpp"
#include "../core/player.hpp"
#include "page_content.hpp"
#include "progress_page.hpp"
#include "touch.hpp"

#include <mutex>
#include <thread>

namespace yadt::ui {

/// Plays a sound, and then others of the same kind in its folder when somebody asks for them.
class SoundView : public brls::List, public Content {
public:
    SoundView(ContentPage& page, std::shared_ptr<const Look> look, Place place);
    ~SoundView() override;
    bool stopped() override;

private:
    /// The bar with how far it is. A finger on it plays from there.
    class PlaceBar : public Bar, public Touchable {
    public:
        explicit PlaceBar(std::function<void(double)> moveTo) : moveTo_(std::move(moveTo)) { setHeight(54); }
        void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
        {
            Bar::draw(vg, x, y + (static_cast<int>(height) - 14) / 2, width, 14, style, ctx);
        }
        void touched(Point at, Point, float) override { moveTo_(std::min(std::max((at.x - x) / width, 0.0f), 1.0f)); }
    private:
        std::function<void(double)> moveTo_;
    };
    /// What the thread tells about the sound that it has open.
    struct Now {
        std::shared_ptr<const Look> look;
        std::size_t file = 0;
        u32 rate = 0, channels = 0;
        double length = 0;
        bool open = false; ///< Or it did not work, and there is an error.
        std::string error;
    };

    void work();
    void open(std::size_t file, std::unique_ptr<Player>& player);
    void step(bool forward);
    void moveTo(double seconds);
    void update();
    Now now() const
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return now_;
    }

    ContentPage& page_;
    const Place place_;
    brls::Label* headline_;
    PlaceBar* bar_;
    brls::Label* details_;
    Ticker* ticker_;

    mutable std::mutex mutex_;
    Now now_;
    Job job_;
    std::atomic<std::size_t> wanted_;                     ///< The file to play.
    std::atomic<bool> playing_ { true }, done_ { false }; ///< `done_`: the thread is over.
    std::atomic<double> position_ { 0 }, moveTo_ { -1 };  ///< In seconds.
    std::atomic<bool> closing_ { false };
    std::thread thread_;
};

} // namespace yadt::ui
