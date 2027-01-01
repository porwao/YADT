// SPDX-License-Identifier: GPL-3.0-or-later
#include "sound_view.hpp"

#include "../console/speaker.hpp"
#include "../core/browse.hpp"
#include "../core/log.hpp"
#include "app.hpp"

namespace yadt::ui {

namespace {

constexpr double Jump = 5; ///< Seconds.

/// "1:05"
std::string minutes(double seconds)
{
    const u64 whole = static_cast<u64>(std::max(seconds, 0.0));
    return std::to_string(whole / 60) + (whole % 60 < 10 ? ":0" : ":") + std::to_string(whole % 60);
}

} // namespace

SoundView::SoundView(ContentPage& page, std::shared_ptr<const Look> look, Place place) : page_(page), place_(std::move(place)), wanted_(place_.index)
{
    headline_ = new brls::Label(brls::LabelStyle::REGULAR, "Opening", true);
    bar_ = new PlaceBar([this](double part) { moveTo(part * now().length); });
    details_ = new brls::Label(brls::LabelStyle::DESCRIPTION, " ", true);
    addView(headline_);
    addView(bar_);
    addView(details_);
    now_.look = std::move(look);
    now_.file = place_.index;
    auto& frame = page.frame();
    frame.registerAction("Pause", brls::Key::A, [this] {
        playing_ = !playing_;
        return true;
    });
    if (place_.around && (neighbour(*place_.around, place_.index, true) || neighbour(*place_.around, place_.index, false))) {
        frame.registerAction("Previous", brls::Key::L, [this] {
            step(false);
            return true;
        });
        frame.registerAction("Next", brls::Key::R, [this] {
            step(true);
            return true;
        });
    }
    frame.registerAction("Save as WAV", brls::Key::X, [this] {
        const Now sound = now();
        if (!sound.look)
            showDialog("There is no sound to save.");
        else
            savePicked(sound.look->content, place_.path);
        return true;
    });
    for (const bool forward : { false, true })
        frame.registerAction("", forward ? brls::Key::DRIGHT : brls::Key::DLEFT, [this, forward] {
            const double waiting = moveTo_;
            moveTo((waiting >= 0 ? waiting : position_.load()) + (forward ? Jump : -Jump));
            return true;
        }, true);
    thread_ = std::thread([this] {
        work();
        done_ = true;
    });
    ticker_ = new Ticker([this] { update(); });
    ticker_->start();
}

SoundView::~SoundView()
{
    ticker_->stop();
    stopped();
    thread_.join();
}

bool SoundView::stopped()
{
    closing_ = true;
    job_.cancel = true;
    return done_;
}

void SoundView::moveTo(double seconds) { moveTo_ = std::min(std::max(seconds, 0.0), std::max(now().length - 0.05, 0.0)); }

void SoundView::step(bool forward)
{
    if (const auto next = neighbour(*place_.around, wanted_, forward)) {
        job_.cancel = true; // The thread may still be opening the one before.
        wanted_ = *next;
    }
}

/// In the thread.
void SoundView::open(std::size_t file, std::unique_ptr<Player>& player)
{
    Now next;
    next.file = file;
    player.reset();
    try {
        if (now_.file == file) // Only this thread changes it.
            next.look = now_.look;
        else {
            auto look = std::make_shared<Look>(lookInto(place_.around->at(file), place_.above, job_));
            if (look->kind != Look::Kind::Sound)
                throw Error("There is no sound in this file. " + look->about);
            next.look = std::move(look);
        }
        player = std::make_unique<Player>(next.look->content);
        next.rate = player->rate();
        next.channels = player->channels();
        next.length = player->length();
    } catch (const Cancelled&) {
        return; // Another one is wanted by now.
    } catch (const std::exception& error) {
        next.error = error.what();
        logLine("Sound: " + next.error);
    }
    position_ = 0;
    moveTo_ = -1;
    next.open = true;
    const std::lock_guard<std::mutex> lock(mutex_);
    now_ = std::move(next);
}

/// Keeps the speakers supplied. Everything that takes time is in here, so the interface never waits.
void SoundView::work()
{
    std::unique_ptr<Player> player;
    std::unique_ptr<console::Speaker> speaker;
    std::vector<std::int16_t> piece(2 * console::Speaker::Piece);
    std::size_t count = 0; // In the piece, not given to the speaker yet.
    std::size_t opened = ~std::size_t(0);
    const auto fail = [&](const std::string& problem) {
        logLine("Sound: " + problem);
        player.reset();
        const std::lock_guard<std::mutex> lock(mutex_);
        now_.error = problem;
    };
    while (!closing_) {
        job_.cancel = false; // Before it asks what is wanted: step() does them in the same order, so none gets lost.
        const std::size_t wanted = wanted_;
        if (wanted != opened) {
            opened = wanted;
            count = 0;
            playing_ = true;
            open(wanted, player);
            continue;
        }
        try {
            if (player && !speaker)
                speaker = std::make_unique<console::Speaker>();
            if (player) {
                const double to = moveTo_.exchange(-1);
                if (to >= 0) {
                    player->moveTo(to);
                    count = 0;
                }
                position_ = std::max(0.0, player->position() - static_cast<double>(speaker->waiting() + count) / Player::Rate);
            }
            if (player && playing_) {
                if (!count)
                    count = player->read(piece.data(), console::Speaker::Piece);
                if (count && speaker->play(piece.data(), count)) {
                    count = 0;
                    continue;
                }
                if (!count && !speaker->waiting()) { // The end. Playing again begins anew.
                    playing_ = false;
                    player->moveTo(0);
                }
            }
        } catch (const std::exception& error) {
            fail(error.what());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void SoundView::update()
{
    const Now sound = now();
    const std::size_t wanted = wanted_;
    const bool opening = wanted != sound.file || !sound.open;
    std::string name = opening || !sound.look ? place_.around ? place_.around->at(wanted)->name() : "" : sound.look->content->name();
    const std::string headline = opening ? "Opening" : !sound.error.empty() ? "This sound cannot be played" : playing_ ? "Playing" : "Paused";
    std::string details = opening ? " " : sound.error;
    bar_->part = -1;
    if (!opening && sound.error.empty()) {
        const double waiting = moveTo_, at = waiting >= 0 ? waiting : position_.load();
        bar_->part = sound.length > 0 ? at / sound.length : 0;
        details = minutes(at) + " of " + minutes(sound.length) + "\n\n" + sound.look->about + ", " + std::to_string(sound.rate) + " Hz, "
            + (sound.channels == 1 ? "mono" : sound.channels == 2 ? "stereo" : std::to_string(sound.channels) + " channels");
    }
    if (headline_->getText() != headline) {
        headline_->setText(headline);
        page_.frame().updateActionHint(brls::Key::A, playing_ ? "Pause" : "Play");
        page_.frame().rebuildHints();
    }
    if (details_->getText() != details)
        details_->setText(details);
    page_.describe(name, place_.around ? std::to_string(wanted + 1) + " of " + std::to_string(place_.around->size()) : "", "\uE0ED \uE0EE  5 seconds");
}

} // namespace yadt::ui
