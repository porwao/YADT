// SPDX-License-Identifier: GPL-3.0-or-later
#include "links_page.hpp"

#include "../console/internet.hpp"
#include "../console/session.hpp"
#include "../core/bookmark_server.hpp"
#include "../core/download.hpp"
#include "../core/link.hpp"
#include "../core/log.hpp"
#include "app.hpp"
#include "keyboard_page.hpp"
#include "progress_page.hpp"

#include <algorithm>

namespace yadt::ui {

namespace {

Bookmarks& bookmarks()
{
    static Bookmarks bookmarks(std::string(console::Root) + "/bookmarks.txt");
    return bookmarks;
}

/// The middle of a long text goes: a link is best known by both ends.
std::string shortened(const std::string& text, std::size_t most)
{
    if (text.size() <= most)
        return text;
    const auto inside = [&text](std::size_t at) { return (static_cast<unsigned char>(text[at]) & 0xc0) == 0x80; }; // In a letter of several bytes.
    std::size_t start = most * 2 / 3, end = text.size() - most / 3;
    while (start && inside(start))
        start--;
    while (end < text.size() && inside(end))
        end++;
    return text.substr(0, start) + " ... " + text.substr(end);
}

/// So much of a text that it fits into a row.
std::string fitting(const std::string& text, unsigned fontSize)
{
    constexpr float RowWidth = 1040;
    NVGcontext* vg = brls::Application::getNVGContext();
    nvgSave(vg);
    nvgFontFaceId(vg, brls::Application::getFontStash()->regular);
    nvgFontSize(vg, static_cast<float>(fontSize));
    std::string fits = shortened(text, 200);
    for (std::size_t most = std::min<std::size_t>(text.size(), 200); most > 20 && nvgTextBounds(vg, 0, 0, fits.c_str(), nullptr, nullptr) > RowWidth; most -= 2)
        fits = shortened(text, most);
    nvgRestore(vg);
    return fits;
}

/// Runs something that changes the bookmarks, and tells if the SD card does not take it.
bool change(const std::function<void()>& run)
{
    try {
        run();
        return true;
    } catch (const Error& error) {
        showDialog(std::string("The bookmarks could not be saved.\n\n") + error.what());
        return false;
    }
}

void startDownload(const std::string& link)
{
    runJob("Download", [link](Job& job) {
        DownloadOptions options;
        options.folder = downloadFolder();
        options.certificates = "romfs:/certificates.pem";
        options.lookUp = console::lookUp;
        options.freeSpace = console::freeSpace;
        const Downloaded file = download(link, options, job);
        std::string text = "Done: " + sizeText(file.size) + " from " + file.server + "\n" + file.path + "\n\nSHA-256, to compare it with the one that some sites show:\n"
            + hex(file.hash.data(), file.hash.size());
        if (!file.encrypted)
            text += "\n\nThis link is not encrypted all the way, so others in the network could have changed the file.";
        if (file.split)
            text += "\n\nThe SD card cannot hold files over 4 GiB, so this one is in pieces. On the PC, python3 yadt.py join puts them together.";
        return text;
    });
}

/// Shows the address of the page where a phone or PC can edit the bookmarks.
class PhonePage : public ProgressPage {
public:
    PhonePage() : ProgressPage("Bookmarks on a phone or PC")
    {
        console::keepAwake(true);
        if (settings().code)
            code_ = newCode();
        try {
            server_.start(bookmarks(), code_, Sharing::HttpPort);
        } catch (const Error& error) {
            error_ = error.what();
            logLine("Bookmarks: " + error_);
        }
        registerAction("Done", brls::Key::B, [] {
            brls::Application::popView();
            return true;
        });
    }
    ~PhonePage() override
    {
        server_.stop();
        console::keepAwake(false);
    }

private:
    void update() override
    {
        if (!error_.empty())
            return tell("This did not work", -1, error_);
        const std::string address = console::ownAddress();
        if (address.empty())
            return tell("The console is not in a network", -1, "Connect it to WiFi or LAN.");
        const std::size_t count = bookmarks().list().size();
        tell("Open this address in the browser of a phone or PC:\n\nhttp://" + address + ":" + std::to_string(server_.port()) + "/" + (code_.empty() ? "" : "\nCode: " + code_), -1,
            "It has to be in the same network as the console. There you can paste links, and change or delete those that are here. What you save is on the console at once.\n\n"
                + (count == 1 ? "1 bookmark" : std::to_string(count) + " bookmarks") + " on the console.");
    }

    BookmarkServer server_;
    std::string code_, error_;
};

class LinksPage : public Page {
public:
    LinksPage()
    {
        setTitle("Downloads");
        bookmarks().load(); // A PC may have changed the file.
        list_ = new brls::List();
        const auto add = [this](const std::string& name, const std::string& description, std::function<void()> run) {
            auto* item = new brls::ListItem(name, description);
            item->registerAction("OK", brls::Key::A, [run = std::move(run)] {
                run();
                return true;
            });
            list_->addView(item);
        };
        add("Download a link", "Type it once. It stays there until you leave YADT, if you need to change something.", [] {
            typeText("Link to download", last(), Typing::Link, [](const std::string& text) {
                last() = text;
                startDownload(text);
            });
        });
        add("Add a bookmark", "For links that you need again. A name comes after the link, if you like.", [this] {
            typeText("Link to keep", last(), Typing::Link, [this](const std::string& text) { keep(text); });
        });
        add("Add and edit bookmarks on a phone or PC", "With a web page that the console shows in your network. Good for long links.", [] { openPage(new PhonePage()); });
        fixed_ = list_->getViewsCount();
        fill();
        setContentView(list_);
        // Rows change only while nothing else is open, as the page below another one still holds on to them.
        ticker_ = new Ticker([this] {
            if (shown_ != bookmarks().version() && hasFocus())
                refill();
        });
        ticker_->start();
    }
    ~LinksPage() override { ticker_->stop(); }

private:
    static constexpr std::size_t None = ~std::size_t(0);

    /// The link that was typed last, to start the next one with.
    static std::string& last()
    {
        static std::string link = "https://";
        return link;
    }

    bool hasFocus()
    {
        for (brls::View* view = brls::Application::getCurrentFocus(); view; view = view->getParent())
            if (view == this)
                return true;
        return false;
    }

    void keep(const std::string& text)
    {
        const Link link = readLink(text);
        if (!change([&] { bookmarks().add({ link.text(), "" }); }))
            return;
        last() = "https://";
        wanted_ = bookmarks().list().size() - 1;
        // It is kept already, so going back here only leaves it without a name.
        const std::string file = nameInLink(link);
        typeText("Name for it, if you like", file.empty() ? link.host : file, Typing::Name, [index = wanted_, link = link.text()](const std::string& name) {
            change([&] { bookmarks().change(index, { link, name }); });
        });
    }

    void edit(std::size_t index, const Bookmark& bookmark)
    {
        askWhich(shortened(bookmark.title(), 60) + "\n\n" + shortened(bookmark.link, 90), {
            { "Change the link", [this, index, bookmark] {
                typeText("Change the link", bookmark.link, Typing::Link, [this, index, name = bookmark.name](const std::string& text) {
                    wanted_ = index;
                    change([&] { bookmarks().change(index, { readLink(text).text(), name }); });
                });
            } },
            { "Change the name", [this, index, bookmark] {
                typeText("Change the name", bookmark.name, Typing::Name, [this, index, link = bookmark.link](const std::string& name) {
                    wanted_ = index;
                    change([&] { bookmarks().change(index, { link, name }); });
                });
            } },
            { "Delete", [this, index, bookmark] {
                askWhich("Delete this bookmark?\n\n" + shortened(bookmark.title(), 60), { { "Cancel", nullptr }, { "Delete", [this, index] {
                    wanted_ = index;
                    change([&] { bookmarks().remove(index); });
                } } });
            } },
        });
    }

    void fill()
    {
        shown_ = bookmarks().version();
        const auto all = bookmarks().list();
        const auto& label = brls::Application::getStyle()->Label;
        list_->addView(new brls::Header("Bookmarks"));
        if (all.empty())
            list_->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "None yet.", true));
        for (std::size_t i = 0; i < all.size(); i++) {
            auto* item = new brls::ListItem(fitting(all[i].title(), label.listItemFontSize), "", fitting(all[i].link, label.descriptionFontSize));
            item->registerAction("Download", brls::Key::A, [link = all[i].link] {
                startDownload(link);
                return true;
            });
            item->registerAction("Edit", brls::Key::X, [this, i, bookmark = all[i]] {
                edit(i, bookmark);
                return true;
            });
            list_->addView(item);
        }
    }
    void refill()
    {
        const std::size_t first = fixed_ + 1; // Behind the header.
        for (std::size_t i = first; i < list_->getViewsCount(); i++)
            if (wanted_ == None && list_->getChild(i) == brls::Application::getCurrentFocus())
                wanted_ = i - first;
        // Nothing in between: in one round, borealis does not take away the frame that a row has just got.
        brls::View* focus = brls::Application::getCurrentFocus();
        brls::Application::giveFocus(nullptr);
        while (list_->getViewsCount() > fixed_) {
            if (focus == list_->getChild(list_->getViewsCount() - 1))
                focus = list_->getChild(0);
            deleteLater(list_->getChild(list_->getViewsCount() - 1));
            list_->removeView(static_cast<int>(list_->getViewsCount() - 1), false);
        }
        fill();
        list_->getContentView()->invalidate(true); // A row has to have its place before the list can scroll to it.
        const std::size_t count = bookmarks().list().size();
        brls::Application::giveFocus(wanted_ != None && count ? list_->getChild(first + std::min(wanted_, count - 1)) : focus);
        wanted_ = None;
    }

    brls::List* list_;
    Ticker* ticker_;
    std::size_t fixed_ = 0;
    std::size_t wanted_ = None; ///< The bookmark to go to when the rows are new.
    unsigned shown_ = 0;
};

} // namespace

std::string downloadFolder() { return std::string(console::Root) + "/Downloads"; }

void openLinks() { openPage(new LinksPage()); }

} // namespace yadt::ui
