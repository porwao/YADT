// SPDX-License-Identifier: GPL-3.0-or-later
#include "yolo_tab.hpp"

#include "../console/extras.hpp"
#include "../console/firmware.hpp"
#include "../console/nand.hpp"
#include "../console/power.hpp"
#include "../console/session.hpp"
#include "../core/log.hpp"
#include "../core/yolo.hpp"
#include "app.hpp"
#include "games_tab.hpp"
#include "progress_page.hpp"

#include <algorithm>
#include <thread>

namespace yadt::ui {

using console::Title;

namespace {

/// What comes first is small, or cannot be had again; what comes last is large, or gets in the way.
enum Stage { Small, Games, Updates, Encrypted, BaseGames, Cartridge, LargePartitions };

/// Everything that YADT can dump, with its size. Takes a moment.
///
/// Other packings of the same data (TAR, NUP, romfs.bin) are left out.
YoloParts findParts(const std::vector<Title>& titles, Job& job)
{
    YoloParts parts;
    const auto sizeOfTree = [&job](const std::function<NodePtr()>& open) -> u64 {
        try {
            std::vector<std::string> unreadable;
            return measure(open(), &job.cancel, &unreadable).bytes;
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) { // The dump tries it anyway and says so then.
            logLine(std::string("Size unknown: ") + error.what());
            return 0;
        }
    };

    for (const auto& extra : console::listExtras()) {
        job.check();
        job.say(extra.name);
        u64 size = 0;
        try {
            size = extra.size ? extra.size(job) : sizeOfTree([&] { Job own; return extra.open(own); });
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) {
            logLine("Not in the YOLO dump: " + extra.name + ": " + error.what());
            continue;
        }
        parts.push_back({ "Extras", extra.name, extra.last ? Cartridge : Small, size, extra.open });
    }

    job.say("Firmware");
    const auto firmware = [](Job& job) { return console::firmwareFolder(job); };
    parts.push_back({ "Firmware", "Firmware, encrypted", Small, sizeOfTree([&] { return firmware(job); }), firmware });

    job.say("NAND");
    for (const auto& partition : console::findPartitions(job))
        if (partition.image)
            parts.push_back({ "NAND", partition.name, partition.size > 0xffffffff ? LargePartitions : Small, partition.size, [image = partition.image](Job&) { return image; } });
    for (const auto& partition : console::findFilePartitions()) {
        // As files, a partition is the same again, but decrypted. The one for the user has the games
        // and is large, though the console holds back what it is using.
        if (!partition.files)
            continue;
        const u64 size = sizeOfTree([&] { return partition.files; });
        parts.push_back({ "NAND", partition.files->name(), size > 0xffffffff ? LargePartitions : Small, size, [files = partition.files](Job&) { return files; } });
    }

    job.say("Games");
    const auto sizes = console::storedSizes(job);
    const auto stored = [&sizes](u64 id) {
        const auto size = sizes.find(id);
        return size == sizes.end() ? 0 : size->second;
    };
    for (const auto& title : titles) {
        const auto slim = std::make_shared<Title>(title);
        slim->icon.clear();
        const u64 game = stored(title.id), update = title.updateVersion ? stored(title.id | 0x800) : 0;
        u64 addOns = 0;
        for (const auto& addOn : title.addOns)
            addOns += stored(addOn.id);
        const auto folderWith = [slim](const console::Choice& choice) {
            return [slim, choice](Job& job) {
                for (const auto& mod : console::modsOf(slim->id))
                    job.problem("This mod can be in the dump: " + mod);
                return gameFolder(*slim, choice, job);
            };
        };
        // Without a way to the updated data, this has the whole base game, and not much of the update.
        const bool joined = !title.updateVersion || console::canJoin(title);
        const std::string name = dumpName(title.name, title.id, std::max(title.version, title.updateVersion));
        parts.push_back({ "Games", gameName(title), Games, game + (joined ? update : 0) + addOns, folderWith({}) });
        // The system hands out updates on every console. For the rest there is only the direct way.
        console::Choice direct;
        direct.update = false;
        if (title.updateVersion) {
            parts.push_back({ "Updates, encrypted", dumpName(title.name, title.id | 0x800, title.updateVersion), Updates, update, [slim](Job& job) {
                try {
                    return encryptedUpdate(*slim);
                } catch (const Cancelled&) {
                    throw;
                } catch (const Error& error) {
                    job.problem(std::string("The system does not hand out the update, so YADT reads it directly: ") + error.what());
                    console::Choice only;
                    only.game = only.addOns = false;
                    return console::encryptedGame(*slim, only, true, job);
                }
            } });
            if (game && joined) {
                console::Choice old;
                old.update = old.addOns = false;
                parts.push_back({ "Games without their update", dumpName(title.name, title.id, title.version), BaseGames, game, folderWith(old) });
            }
        }
        parts.push_back({ "Games, encrypted", name, Encrypted, game + addOns, [slim, direct](Job& job) { return console::encryptedGame(*slim, direct, true, job); } });
    }
    sortParts(parts);
    return parts;
}

/// "Games 100.0 GB, NAND 500.0 GB": in few lines, because this text cannot be scrolled.
std::string breakdown(const YoloParts& parts)
{
    std::vector<std::pair<std::string, u64>> groups;
    for (const auto& part : parts) {
        const auto group = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == part.folder; });
        if (group == groups.end())
            groups.emplace_back(part.folder, part.size);
        else
            group->second += part.size;
    }
    std::string text;
    for (const auto& group : groups)
        text += (text.empty() ? "" : "  |  ") + group.first + ": " + sizeText(group.second);
    return text;
}

std::string cardFolder() { return std::string(console::Root) + "/" + YoloFolder; }

const char* const HandsOff = "Do not touch the console, its cable, the SD card, a cartridge or the POWER button.";
const char* const Silence = "For some minutes nothing had moved, so the HOME button works again. If YADT hangs, press HOME and close it there.";

/// Everything onto the SD card. Without a way to stop it.
class YoloCardPage : public ProgressPage {
public:
    YoloCardPage(const YoloParts& parts, CopyOptions options, bool again) : ProgressPage("YOLO Dump to the SD card"), dump_(parts, cardFolder(), std::move(options), again)
    {
        console::keepAwake(true);
        home_ = std::make_unique<console::HomeLock>();
        locked_ = home_->locked();
        thread_ = std::thread([this] {
            dump_.run();
            finished_ = true;
        });
        registerAction("", brls::Key::B, [] { return true; }, true);
    }
    ~YoloCardPage() override
    {
        dump_.stop(); // Only when the whole app ends.
        thread_.join();
        console::keepAwake(false);
    }

private:
    void update() override
    {
        if (finished_) {
            if (home_)
                finish();
            return;
        }
        const auto status = dump_.status();
        const std::string mark = status.mark();
        if (mark != mark_) {
            mark_ = mark;
            home_->alive();
        }
        progress_.update(clockTime(), status.done, status.total);
        std::string details = "Part " + std::to_string(status.part) + " of " + std::to_string(status.parts) + ": " + status.name + "\n" + status.current + "\n\n"
            + std::to_string(static_cast<int>(progress_.part() * 100)) + " %, " + sizeText(status.done.bytes) + " of about " + sizeText(status.total.bytes);
        if (progress_.secondsLeft() >= 0)
            details += "\n" + speedText(progress_);
        if (status.failed)
            details += "\n" + std::to_string(status.failed) + (status.failed == 1 ? " part" : " parts") + " could not be saved so far";
        details += std::string("\n\n") + (locked_ && !home_->locked() ? Silence : HandsOff);
        tell("YOLO Dump is running", progress_.part(), details);
    }

    void finish()
    {
        home_.reset();
        console::keepAwake(false);
        const auto status = dump_.status();
        std::string text = "YOLO Dump finished: " + std::to_string(status.parts - status.failed) + " of " + std::to_string(status.parts) + " parts are saved\n"
            + cardFolder();
        std::string details = std::to_string(status.files) + " files, " + sizeText(status.bytes) + (status.skipped ? ", and " + std::to_string(status.skipped) + " parts from before" : "")
            + ". \"" + YoloDump::Report + "\" there says what became of each part.\n";
        if (status.split)
            details += "Files over 4 GiB are in pieces. On the PC, python3 yadt.py join puts them together.\n";
        tell(text, -1, details + "\n" + problemText(dump_.problems(), std::string(console::Root) + "/yadt.log", 6));
        registerAction("Back", brls::Key::B, [] {
            brls::Application::popView();
            return true;
        });
        rebuildHints();
    }

    YoloDump dump_;
    Progress progress_;
    std::unique_ptr<console::HomeLock> home_; ///< While it runs.
    bool locked_ = false;
    std::string mark_;
    std::thread thread_;
    std::atomic<bool> finished_ { false };
};

/// Everything to the PC, which fetches it. Locked from the first byte until the PC has everything
/// or has asked for nothing for a while: YADT cannot know whether a PC on USB still wants more.
class YoloPcPage : public ProgressPage {
public:
    static constexpr double Pause = 120; ///< Seconds.

    explicit YoloPcPage(const YoloParts& parts) : ProgressPage("YOLO Dump to the PC"), size_(sizeOf(parts))
    {
        console::keepAwake(true);
        if (settings().code)
            code_ = newCode();
        Sharing::Options options;
        options.root = yoloTree(parts, [this](const std::string& text) { problem(text); });
        options.usb = true;
        options.code = code_;
        options.yolo = yoloJson(parts);
        try {
            sharing_.start(std::move(options));
        } catch (const std::exception& error) {
            error_ = error.what();
        }
        registerAction("Stop sharing", brls::Key::B, [this] {
            if (!home_)
                brls::Application::popView();
            return true;
        });
    }
    ~YoloPcPage() override
    {
        sharing_.stop();
        console::keepAwake(false);
    }

private:
    void problem(const std::string& text)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (std::find(problems_.begin(), problems_.end(), text) != problems_.end())
            return; // The PC asked again.
        logLine("YOLO: " + text);
        problems_.push_back(text);
    }

    void lock(bool on, bool done)
    {
        if (on == static_cast<bool>(home_) && done == done_)
            return;
        done_ = done;
        home_ = on ? std::make_unique<console::HomeLock>() : nullptr;
        registerAction(on ? "" : done ? "Back" : "Stop sharing", brls::Key::B, [this] {
            if (!home_)
                brls::Application::popView();
            return true;
        }, on);
        rebuildHints();
    }

    void update() override
    {
        if (!error_.empty()) {
            tell("This did not work", -1, error_);
            return;
        }
        const double now = clockTime();
        const u64 bytes = sharing_.bytes();
        if (bytes != bytes_) {
            bytes_ = bytes;
            moved_ = now;
        }
        const bool done = sharing_.yoloDone();
        lock(bytes && !done && now - moved_ < Pause, done);
        if (home_)
            home_->alive();
        progress_.update(now, { bytes, 0 }, { std::max(size_, bytes), 0 });

        std::string text;
        if (home_ || done)
            text = sizeText(bytes) + (done ? "" : " of about " + sizeText(size_)) + ", " + std::to_string(sharing_.files()) + " files done\n"
                + (home_ ? (progress_.secondsLeft() >= 0 ? speedText(progress_) + "\n" : "") + sharing_.current() + "\n\n" + HandsOff + "\n" : "\n");
        else {
            if (bytes)
                text = "The PC has fetched " + sizeText(bytes) + " of about " + sizeText(size_) + ", and nothing for two minutes. If it has everything, stop here.\n\n";
            const std::string address = console::ownAddress();
            const std::string folder = std::string("\"") + YoloFolder + "\"";
            if (sharing_.usb())
                text += "USB: " + (sharing_.usbConnected() ? "connected. Copy the folder " + folder + " from the console, which shows up like a phone, to the PC."
                                                           : "connect the console to the PC with a USB cable, then copy the folder " + folder + ".") + "\n\n";
            if (!address.empty() && sharing_.http())
                text += "WiFi or LAN: python3 yadt.py " + address + (code_.empty() ? "" : " --code " + code_) + " yolo dumps\n"
                    + "It fetches everything by itself, goes on after a break and tells when the PC has too little space.\n\n";
            else
                text += "WiFi or LAN: the console is not in a network.\n\n";
            if (!address.empty() && sharing_.http())
                text += "Browser: http://" + address + ":" + std::to_string(sharing_.httpPort()) + "/" + (code_.empty() ? "" : "   Code: " + code_) + "\n\n";
        }
        for (const auto& problem : sharing_.problems())
            text += problem + "\n";
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (!problems_.empty())
                text += "\n" + std::to_string(problems_.size()) + (problems_.size() == 1 ? " problem" : " problems") + " so far. The last one:\n" + problems_.back();
        }
        tell(done ? "YOLO Dump finished: the PC has everything it could get" : home_ ? "YOLO Dump is running" : bytes ? "Waiting for the PC" : "Everything is ready for the PC: about " + sizeText(size_),
            home_ ? progress_.part() : -1, text);
    }

    const u64 size_;
    Sharing sharing_;
    Progress progress_;
    std::unique_ptr<console::HomeLock> home_;
    std::string code_, error_;
    u64 bytes_ = 0;
    double moved_ = 0;
    bool done_ = false;
    std::mutex mutex_;
    std::vector<std::string> problems_;
};

void toCard(const std::shared_ptr<const YoloParts>& parts, bool again)
{
    CopyOptions options;
    options.verify = settings().verify;
    options.checksums = settings().checksums;
    options.tar = settings().tar;
    options.freeSpace = [](const std::string& folder) {
        const u64 free = console::freeSpace(folder), reserve = 0x4000000; // For the report and the system.
        return free > reserve ? free - reserve : 0;
    };
    // An earlier dump makes room when it is deleted, and leaves less to do when it stays.
    const auto finished = finishedParts(cardFolder());
    u64 there = 0;
    for (const auto& part : *parts)
        there += finished.count(part.path()) ? part.size : 0;
    const u64 free = console::freeSpace(console::Root) + (again ? there : 0), needed = sizeOf(*parts) - (again ? 0 : there);
    std::string text = "Needs about " + sizeText(needed) + ", free: " + sizeText(free) + ".";
    if (needed > free)
        text += "\nWARNING: NOT ENOUGH SPACE. What does not fit is left out.";
    if (!canHoldLargeFiles(console::Root))
        text += "\nThis card is FAT32, so files over 4 GiB are split. On the PC, yadt.py join puts them together.";
    askFirst(text + "\n\nLast question: after it, there is no way to stop.", [parts, options, again] { openPage(new YoloCardPage(*parts, options, again)); });
}

void askWhere(const std::shared_ptr<const YoloParts>& parts)
{
    const auto pc = [parts] {
        askFirst("To the PC: it needs about " + sizeText(sizeOf(*parts)) + " of free space. YADT cannot see how much it has, so look there first.\n\n"
                 "This is the last question. Once the PC starts to copy, there is no way to stop here.", [parts] { openPage(new YoloPcPage(*parts)); });
    };
    const auto card = [parts] {
        const auto finished = finishedParts(cardFolder());
        if (finished.empty())
            return toCard(parts, true);
        askWhich("There is a YOLO dump on the SD card already, with " + std::to_string(finished.size()) + " finished parts. Go on with what is missing, or delete it and start over?",
            { { "Go on", [parts] { toCard(parts, false); } }, { "Delete, start over", [parts] { toCard(parts, true); } }, { "Cancel", nullptr } });
    };
    askWhich("Where should everything go?\n\nPC: over USB, WiFi or LAN.", { { "PC", pc }, { "SD card", card }, { "Cancel", nullptr } });
}

/// One warning after the other, then where to.
void warn(const std::shared_ptr<const YoloParts>& parts)
{
    askFirst("YOLO Dump tries to dump EVERYTHING that YADT can dump: about " + sizeText(sizeOf(*parts)) + " in " + std::to_string(parts->size()) + " parts.\n\n"
             "It takes many hours and can fail at any point. What fails is noted, and the next part follows.", [parts] {
        const auto power = console::power();
        std::string state = "1. Plug it into the wall.";
        if (power.battery >= 0)
            state += (power.charger ? " Now: plugged in, " : " Now: NOT PLUGGED IN, ") + std::to_string(power.battery) + " %.";
        askFirst("Get the console ready:\n" + state + "\n2. System Settings, Sleep Mode, Auto-Sleep: Never.\n3. Put it where nobody touches it.", [parts] {
            askFirst("Once it runs, there is NO WAY TO STOP IT, and the HOME button does nothing until it is over.\n\n"
                     "Do not touch the console, its cable, the SD card, a cartridge or the POWER button.", [parts] {
                askFirst("This dump has your console's own keys, calibration data, save data and pictures. Keep it for yourself and never upload it anywhere.\n\n"
                         "YADT only reads. It cannot put any of this back.", [parts] { askWhere(parts); });
            });
        });
    });
}

class YoloTab : public brls::List {
public:
    explicit YoloTab(const std::vector<Title>& titles) : titles_(titles)
    {
        for (auto& title : titles_)
            title.icon = Bytes();
        addView(new brls::Label(brls::LabelStyle::DESCRIPTION,
            "Tries to dump absolutely everything that YADT can dump. It takes many hours and can fail at any point. Once it runs, you can neither stop it nor go to the "
            "HOME Menu, and nobody should touch the console.", true));
        button_ = new brls::ListItem("YOLO Dump", "Asks a few questions first.");
        button_->setValue("Calculating", true);
        button_->registerAction("OK", brls::Key::A, [this] {
            if (parts_)
                warn(parts_);
            else
                showDialog(ready_ ? "YADT could not find out what there is to dump.\n\n" + error_ : "YADT is still calculating how much this would be. Try again in a moment.");
            return true;
        });
        addView(button_);
        details_ = new brls::Label(brls::LabelStyle::DESCRIPTION, " ", true);
        addView(details_);
    }
    ~YoloTab() override
    {
        job_.cancel = true;
        if (thread_.joinable())
            thread_.join();
        if (ticker_)
            ticker_->stop();
    }
    /// Calculates when somebody looks at it for the first time.
    void willAppear(bool resetState) override
    {
        List::willAppear(resetState);
        if (ticker_ || ready_)
            return;
        ticker_ = new Ticker([this] { update(); });
        ticker_->start();
        thread_ = std::thread([this] {
            try {
                found_ = std::make_shared<YoloParts>(findParts(titles_, job_));
                logLine("YOLO Dump: " + std::to_string(found_->size()) + " parts, about " + sizeText(sizeOf(*found_)));
            } catch (const std::exception& error) {
                error_ = error.what();
                logLine("YOLO Dump: " + error_);
            }
            ready_ = true;
        });
    }

private:
    void update()
    {
        if (!ready_) {
            details_->setText("Calculating how much this would be: " + job_.current());
            return;
        }
        if (shown_)
            return;
        shown_ = true;
        parts_ = found_;
        if (!parts_) {
            button_->setValue("Unknown", true);
            details_->setText(error_);
            return;
        }
        const u64 size = sizeOf(*parts_), free = console::freeSpace(console::Root);
        button_->setValue("about " + sizeText(size));
        details_->setText("Free on the SD card: " + sizeText(free) + (size > free ? ". That is NOT enough for everything." : ".") + "\n\n" + breakdown(*parts_));
    }

    std::vector<Title> titles_;
    brls::ListItem* button_;
    brls::Label* details_;
    Ticker* ticker_ = nullptr;
    Job job_;
    std::thread thread_;
    std::atomic<bool> ready_ { false };
    std::shared_ptr<YoloParts> found_;       ///< Of the thread, until `ready_`.
    std::shared_ptr<const YoloParts> parts_; ///< Of the screen.
    std::string error_;
    bool shown_ = false;
};

} // namespace

brls::View* yoloTab(const std::vector<Title>& titles) { return new YoloTab(titles); }

} // namespace yadt::ui
