// SPDX-License-Identifier: GPL-3.0-or-later
#include "app.hpp"

#include "../console/session.hpp"
#include "../console/updates.hpp"
#include "../core/disk.hpp"
#include "../core/log.hpp"
#include "../core/output.hpp"
#include "progress_page.hpp"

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
        read("tar", tar);
    }
}

void Settings::save() const
{
    std::ofstream file(settingsPath(), std::ios::trunc);
    file << "verify=" << verify << "\nchecksums=" << checksums << "\ncode=" << code << "\nreceive=" << receive << "\ngrid=" << grid << "\ntar=" << tar << "\n";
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
    constexpr std::size_t Width = 34, Lines = 7; // What a dialog has room for in large letters.
    std::size_t lines = 1, column = 0;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find_first_of(" \n", at), text.size());
        if (column && column + end - at > Width) {
            lines++;
            column = 0;
        }
        if (end > at)
            lines += (end - at - 1) / Width; // A word longer than that, such as a link.
        column += (end - at) % Width + 1;
        if (end < text.size() && text[end] == '\n') {
            lines++;
            column = 0;
        }
        at = end + 1;
    }
    if (lines <= Lines)
        return new Even<brls::Dialog>(text);
    return new Even<brls::Dialog>(new brls::Label(brls::LabelStyle::DESCRIPTION, text, true));
}

void askWhich(const std::string& text, const std::vector<std::pair<std::string, std::function<void()>>>& answers)
{
    auto* dialog = dialogWith(text);
    for (const auto& answer : answers)
        dialog->addButton(answer.first, [dialog, run = answer.second](brls::View*) { run ? dialog->close(run) : dialog->close(); });
    dialog->setCancelable(true);
    dialog->open();
}

void showDialog(const std::string& text) { askWhich(text, { { "OK", nullptr } }); }

void askFirst(const std::string& text, std::function<void()> confirmed)
{
    askWhich(text, { { "Cancel", nullptr }, { "Continue", std::move(confirmed) } });
}

namespace {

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
            tell(result_, -1, problemText(job_.problems(), std::string(console::Root) + "/yadt.log"));
            rebuildHints();
            return;
        }
        const u64 done = job_.done, total = job_.total, files = job_.filesDone, filesTotal = job_.filesTotal;
        std::string details = job_.current();
        if (total) {
            progress_.update(clockTime(), { done + job_.checked, files }, { total + job_.toCheck, filesTotal });
            details += "\n" + std::to_string(static_cast<int>(progress_.part() * 100)) + " %, " + sizeText(done) + " of " + sizeText(total);
            if (filesTotal > 1)
                details += ", file " + std::to_string(std::min(files + 1, filesTotal)) + " of " + std::to_string(filesTotal);
            if (progress_.secondsLeft() >= 0)
                details += "\n" + speedText(progress_);
        } else if (done) { // A download whose size the server does not tell.
            progress_.update(clockTime(), { done, 0 }, {});
            details += "\n" + sizeText(done) + " so far, " + sizeText(progress_.bytesPerSecond()) + "/s";
        }
        if (const auto problems = job_.problems().size())
            details += "\n" + std::to_string(problems) + (problems == 1 ? " problem so far" : " problems so far");
        tell(stopping_ ? "Stopping" : "Working. Do not take out the SD card or a cartridge.", total ? progress_.part() : -1, details);
    }

    Job job_;
    Progress progress_;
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
            tell("Preparing", -1, job_.current());
            return;
        }
        if (job_.cancel) {
            tell("Stopped", -1, "Press B to go back.");
            return;
        }
        if (!error_.empty()) {
            tell("This did not work", -1, error_);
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
        const u64 bytes = sharing_.bytes();
        progress_.update(clockTime(), { bytes, 0 }, {});
        if (bytes)
            text += sizeText(bytes) + " sent or received, " + std::to_string(sharing_.files()) + " files done, " + sizeText(progress_.bytesPerSecond()) + "/s\n" + sharing_.current();
        tell("Sharing until you press B", -1, text);

        const std::string received = sharing_.received();
        if (!received.empty())
            offerInstall(received);
    }

    Job job_;
    Sharing sharing_;
    Progress progress_;
    std::thread thread_;
    std::mutex mutex_;
    std::unique_ptr<console::UpdateShare> update_;
    std::string code_, error_;
    bool nand_ = false;
    std::atomic<bool> ready_ { false };
};

} // namespace

void runJob(const std::string& title, std::function<std::string(Job&)> work) { openPage(new JobPage(title, std::move(work))); }

void share(ShareRequest request) { openPage(new SharePage(std::move(request))); }

void saveToCard(const std::string& title, const std::string& folder, std::function<NodePtr(Job&)> make, Pack pack)
{
    runJob(title, [folder, make = std::move(make), tar = pack == Pack::Always || (pack == Pack::AsSet && settings().tar)](Job& job) {
        const NodePtr node = make(job);
        CopyOptions options;
        options.verify = settings().verify;
        options.checksums = settings().checksums;
        options.tar = tar;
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
