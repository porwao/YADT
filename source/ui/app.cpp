// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.hpp"

#include "../console/session.hpp"
#include "../console/updates.hpp"
#include "../core/disk.hpp"
#include "../core/log.hpp"
#include "../core/output.hpp"

#include <algorithm>
#include <fstream>
#include <thread>

namespace yadt::ui {

static std::string settingsPath() { return std::string(console::Root) + "/settings.txt"; }

void Settings::load()
{
    std::ifstream file(settingsPath());
    for (std::string line; std::getline(file, line);) {
        const auto read = [&line](const char* name, bool& value) {
            const std::string start = std::string(name) + "=";
            if (!line.compare(0, start.size(), start))
                value = line.substr(start.size()) == "1";
        };
        read("verify", verify);
        read("checksums", checksums);
        read("code", code);
        read("receive", receive);
        read("grid", grid);
    }
}

void Settings::save() const
{
    std::ofstream file(settingsPath(), std::ios::trunc);
    file << "verify=" << verify << "\nchecksums=" << checksums << "\ncode=" << code << "\nreceive=" << receive << "\ngrid=" << grid << "\n";
    if (!file.flush())
        logLine("The settings could not be saved");
}

Settings& settings()
{
    static Settings settings = [] {
        Settings loaded;
        loaded.load();
        return loaded;
    }();
    return settings;
}

/// Long texts are smaller, or the buttons would be below the screen.
static brls::Dialog* dialogWith(const std::string& text)
{
    if (text.size() < 220 && std::count(text.begin(), text.end(), '\n') < 6)
        return new brls::Dialog(text);
    return new brls::Dialog(new brls::Label(brls::LabelStyle::DESCRIPTION, text, true));
}

void showDialog(const std::string& text)
{
    auto* dialog = dialogWith(text);
    dialog->addButton("OK", [dialog](brls::View*) { dialog->close(); });
    dialog->setCancelable(true);
    dialog->open();
}

void askFirst(const std::string& text, std::function<void()> confirmed)
{
    auto* dialog = dialogWith(text);
    dialog->addButton("Cancel", [dialog](brls::View*) { dialog->close(); });
    dialog->addButton("Continue", [dialog, confirmed](brls::View*) { dialog->close(confirmed); });
    dialog->setCancelable(true);
    dialog->open();
}

namespace {

/// Shows `update`'s text ten times a second, on the thread that draws.
class Ticker : public brls::RepeatingTask {
public:
    explicit Ticker(std::function<void()> update) : RepeatingTask(100), update_(std::move(update)) {}
    void run(retro_time_t time) override
    {
        update_();
        RepeatingTask::run(time);
    }
private:
    std::function<void()> update_;
};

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

/// A page of text with a progress bar.
class ProgressPage : public brls::AppletFrame {
public:
    explicit ProgressPage(const std::string& title) : AppletFrame(true, true)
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
    ~ProgressPage() override { ticker_->stop(); }

protected:
    virtual void update() = 0;
    void show(const std::string& headline, u64 done, u64 total, const std::string& details)
    {
        if (headline_->getText() != headline)
            headline_->setText(headline);
        if (details_->getText() != details)
            details_->setText(details.empty() ? " " : details);
        bar_->part = total ? static_cast<double>(done) / total : -1;
    }

private:
    brls::Label* headline_;
    Bar* bar_;
    brls::Label* details_;
    Ticker* ticker_;
};

/// Bytes per second over the last few seconds.
class Speed {
public:
    u64 of(u64 bytes)
    {
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - since_).count();
        if (seconds >= 1) {
            const double current = bytes >= before_ ? (bytes - before_) / seconds : 0;
            speed_ = speed_ ? speed_ * 0.7 + current * 0.3 : current;
            before_ = bytes;
            since_ = now;
        }
        return speed_;
    }
private:
    std::chrono::steady_clock::time_point since_ = std::chrono::steady_clock::now();
    u64 before_ = 0;
    double speed_ = 0;
};

std::string timeText(u64 seconds)
{
    if (seconds >= 3600)
        return std::to_string(seconds / 3600) + " h " + std::to_string(seconds / 60 % 60) + " min";
    return seconds >= 60 ? std::to_string(seconds / 60) + " min" : std::to_string(seconds) + " s";
}

class JobPage : public ProgressPage {
public:
    JobPage(const std::string& title, std::function<std::string(Job&)> work) : ProgressPage(title)
    {
        console::keepAwake(true);
        thread_ = std::thread([this, title, work = std::move(work)] {
            std::string text;
            try {
                text = work(job_);
            } catch (const Cancelled&) {
                text = "Stopped. Nothing unfinished was left on the SD card.";
            } catch (const std::exception& error) {
                text = std::string("This did not work.\n\n") + error.what();
            }
            logLine(title + ": " + text);
            result_ = std::move(text);
            finished_ = true;
        });
        registerAction("Stop", brls::Key::B, [this] {
            if (finished_) {
                brls::Application::popView();
                return true;
            }
            job_.cancel = true;
            stopping_ = true;
            return true;
        });
    }
    ~JobPage() override
    {
        job_.cancel = true;
        if (thread_.joinable())
            thread_.join();
        console::keepAwake(false);
    }

private:
    void update() override
    {
        if (finished_) {
            if (shown_)
                return;
            shown_ = true;
            updateActionHint(brls::Key::B, "Back");
            std::string details;
            const auto problems = job_.problems();
            for (std::size_t i = 0; i < problems.size() && i < 12; i++)
                details += problems[i] + "\n";
            if (problems.size() > 12)
                details += "and " + std::to_string(problems.size() - 12) + " more, all in " + console::Root + "/yadt.log";
            show(result_, 0, 0, details);
            rebuildHints();
            return;
        }
        const u64 done = job_.done, total = job_.total, speed = speed_.of(done);
        std::string details = job_.current();
        if (total) {
            details += "\n" + std::to_string(done / std::max<u64>(total / 100, 1)) + " %, " + sizeText(done) + " of " + sizeText(total);
            if (speed) {
                details += ", " + sizeText(speed) + "/s";
                if (total > done)
                    details += ", " + timeText((total - done) / speed) + " left";
            }
        }
        if (job_.filesTotal > 1)
            details += "\nFile " + std::to_string(std::min<u64>(job_.filesDone + 1, job_.filesTotal)) + " of " + std::to_string(job_.filesTotal);
        if (const auto problems = job_.problems().size())
            details += "\n" + std::to_string(problems) + (problems == 1 ? " problem so far" : " problems so far");
        show(stopping_ ? "Stopping" : "Working. Do not take out the SD card or a cartridge.", done, total, details);
    }

    Job job_;
    Speed speed_;
    std::thread thread_;
    std::string result_;
    std::atomic<bool> finished_ { false };
    bool stopping_ = false, shown_ = false;
};

class SharePage : public ProgressPage {
public:
    explicit SharePage(ShareRequest request) : ProgressPage(request.title)
    {
        console::keepAwake(true);
        if (settings().code && request.network)
            code_ = newCode();
        nand_ = !request.partitions.empty();
        thread_ = std::thread([this, request = std::move(request)] {
            try {
                Sharing::Options options;
                options.root = request.make(job_);
                job_.check();
                options.usb = request.usb;
                options.http = options.ftp = request.network;
                options.partitions = request.network ? request.partitions : std::vector<Partition>();
                options.code = code_;
                if (settings().receive)
                    options.inbox = std::string(console::Root) + "/updates-to-install";
                options.freeSpace = [] { return console::freeSpace(console::Root); };
                options.shareUpdate = [this](u64 application, u32 peer) { return shareUpdate(application, peer); };
                sharing_.start(std::move(options));
            } catch (const Cancelled&) {
            } catch (const std::exception& error) {
                error_ = error.what();
            }
            ready_ = true;
        });
        registerAction("Stop sharing", brls::Key::B, [this] {
            job_.cancel = true;
            if (ready_)
                brls::Application::popView();
            return true;
        });
    }
    ~SharePage() override
    {
        job_.cancel = true;
        if (thread_.joinable())
            thread_.join();
        sharing_.stop();
        update_.reset();
        console::keepAwake(false);
    }

private:
    UpdateInfo shareUpdate(u64 application, u32 peer)
    {
        const UpdateInfo info = console::installedUpdate(application, titleId(application));
        const std::lock_guard<std::mutex> lock(mutex_);
        update_.reset(); // One at a time.
        update_ = std::make_unique<console::UpdateShare>(application, peer);
        return info;
    }

    void update() override
    {
        if (!ready_) {
            show("Preparing", 0, 0, job_.current());
            return;
        }
        if (job_.cancel) {
            show("Stopped", 0, 0, "Press B to go back.");
            return;
        }
        if (!error_.empty()) {
            show("This did not work", 0, 0, error_);
            return;
        }
        std::string text;
        if (sharing_.usb())
            text += std::string("USB: ") + (sharing_.usbConnected() ? "connected. The console shows up on the PC like a phone."
                                                                    : "connect the console to the PC with a USB cable.") + "\n\n";
        if (sharing_.http() || sharing_.ftp()) {
            const std::string address = console::ownAddress();
            if (address.empty())
                text += "The console is not in a network. Connect it to WiFi or LAN.\n\n";
            else {
                if (sharing_.http())
                    text += "Browser: http://" + address + ":" + std::to_string(sharing_.httpPort()) + "/\n";
                if (sharing_.ftp())
                    text += "FTP: " + address + ", port " + std::to_string(sharing_.ftpPort()) + ", any user name" + (code_.empty() ? "" : ", the code as password") + "\n";
                if (sharing_.nand())
                    text += "NAND for net_pull.py of cheeky-nands: port " + std::to_string(sharing_.nandPort()) + "\n";
                if (!code_.empty())
                    text += "Code: " + code_ + "\n";
                if (sharing_.http())
                    text += "yadt.py: python3 yadt.py " + address + (code_.empty() ? "" : " --code " + code_) + (nand_ ? " nand backup\n" : " list\n");
                text += "\n";
            }
        }
        for (const auto& problem : sharing_.problems())
            text += problem + "\n";
        const u64 bytes = sharing_.bytes(), speed = speed_.of(bytes);
        if (bytes)
            text += sizeText(bytes) + " sent or received, " + std::to_string(sharing_.files()) + " files done, " + sizeText(speed) + "/s\n" + sharing_.current();
        show("Sharing until you press B", 0, 0, text);

        const std::string received = sharing_.received();
        if (!received.empty())
            offerInstall(received);
    }

    Job job_;
    Sharing sharing_;
    Speed speed_;
    std::thread thread_;
    std::mutex mutex_;
    std::unique_ptr<console::UpdateShare> update_;
    std::string code_, error_;
    bool nand_ = false;
    std::atomic<bool> ready_ { false };
};

} // namespace

/// Without the + button, which would end the app, and what it is doing, at one touch.
static void open(brls::AppletFrame* page)
{
    brls::Application::pushView(page);
    page->registerAction("", brls::Key::PLUS, [] { return true; }, true);
    page->rebuildHints();
}

void runJob(const std::string& title, std::function<std::string(Job&)> work) { open(new JobPage(title, std::move(work))); }

void share(ShareRequest request) { open(new SharePage(std::move(request))); }

void saveToCard(const std::string& title, const std::string& folder, std::function<NodePtr(Job&)> make)
{
    runJob(title, [folder, make = std::move(make)](Job& job) {
        const NodePtr node = make(job);
        CopyOptions options;
        options.verify = settings().verify;
        options.checksums = settings().checksums;
        options.freeSpace = console::freeSpace;
        const std::string to = std::string(console::Root) + (folder.empty() ? "" : "/" + folder);
        const CopyResult result = copyTo(node, to, options, job);
        std::string text = (job.problems().empty() ? "Done: " : "Done, but not everything could be read: ") + std::to_string(result.files)
            + (result.files == 1 ? " file, " : " files, ") + sizeText(result.bytes) + "\n" + result.path;
        if (result.split)
            text += "\n\nThe SD card cannot hold files over 4 GiB, so large files are in pieces. On the PC, python3 yadt.py join puts them together.";
        return text;
    });
}

void offerInstall(const std::string& path)
{
    try {
        const auto package = std::make_shared<UpdatePackage>(diskNode(path.substr(path.rfind('/') + 1), path));
        const UpdateInfo& update = package->info();
        const std::string problem = console::installProblem(update);
        std::string text = "Install this update?\n\n" + update.name + "\n" + titleId(update.id) + ", v" + std::to_string(update.version) + ", " + sizeText(package->size())
            + "\n\nThe console's own system installs it, for this one game only.";
        if (!problem.empty())
            text += "\n\nWARNING: " + problem;
        askFirst(text, [package, name = update.name] {
            runJob("Install " + name, [package](Job& job) {
                console::installUpdate(*package, job);
                return std::string("The update is installed.");
            });
        });
    } catch (const Error& error) {
        showDialog(std::string("This file cannot be installed.\n\n") + error.what());
    }
}

} // namespace yadt::ui
