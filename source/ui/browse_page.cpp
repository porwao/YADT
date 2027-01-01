// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse_page.hpp"

#include "../console/session.hpp"
#include "../core/browse.hpp"
#include "../core/log.hpp"
#include "../core/look.hpp"
#include "app.hpp"
#include "picture_view.hpp"
#include "progress_page.hpp"
#include "sound_view.hpp"

#include <thread>

namespace yadt::ui {

void savePicked(const NodePtr& node, const Path& folder)
{
    saveToCard("Save " + node->name(), folderForPicked(folder), [node](Job&) { return node; });
}

namespace {

using LookPtr = std::shared_ptr<const Look>;

std::string pathText(const Path& path)
{
    std::string text;
    for (const auto& name : path)
        text += (text.empty() ? "" : " / ") + name;
    return text;
}

brls::Label* text(const std::string& content) { return new brls::Label(brls::LabelStyle::DESCRIPTION, content, true); }

std::function<bool()> always(std::function<void()> work)
{
    return [work = std::move(work)] {
        work();
        return true;
    };
}

/// The rows of a list. They are made when they are needed.
struct Entries {
    std::size_t count = 0;
    std::function<std::string(std::size_t)> name;
    std::function<brls::ListItem*(std::size_t)> item;
    Path path;
};
using EntriesPtr = std::shared_ptr<const Entries>;

void openGroup(const EntriesPtr& entries, std::size_t first, std::size_t last);

/// The entries from `first` to before `last`, or groups of them if they are too many for one list.
void addEntries(brls::List* list, const EntriesPtr& entries, std::size_t first, std::size_t last)
{
    const auto groups = groupsOf(last - first);
    for (const auto& group : groups) {
        const std::size_t from = first + group.first, to = first + group.second;
        auto* item = new brls::ListItem(entries->name(from), "", "to " + entries->name(to - 1));
        item->setValue(std::to_string(to - from) + " entries", true, false);
        item->registerAction("Open", brls::Key::A, always([entries, from, to] { openGroup(entries, from, to); }));
        list->addView(item);
    }
    for (std::size_t i = first; groups.empty() && i < last; i++)
        list->addView(entries->item(i));
}

void openGroup(const EntriesPtr& entries, std::size_t first, std::size_t last)
{
    auto* page = new Page();
    page->setTitle(entries->path.back());
    auto* list = new brls::List();
    list->addView(text(pathText(entries->path) + "\nEntries " + std::to_string(first + 1) + " to " + std::to_string(last) + " of " + std::to_string(entries->count)));
    addEntries(list, entries, first, last);
    page->setContentView(list);
    page->registerAction("Back", brls::Key::B, always([] { brls::Application::popView(); }));
    openPage(page);
}

/// What somebody has opened: a folder, or a file that turns out to be an archive, textures, a sound or
/// something else. Finding that out can take the console a while, so it happens in a thread.
class LookPage : public Page, public ContentPage {
public:
    using Make = std::function<Look(Job&)>;
    /// `file`: what somebody has opened, if it is not a folder.
    LookPage(const std::string& title, Make make, Place place, NodePtr file = nullptr) : place_(std::move(place)), file_(std::move(file))
    {
        prepare(title);
        thread_ = std::thread([this, make = std::move(make)] {
            try {
                auto look = std::make_shared<Look>(make(job_));
                if (look->kind == Look::Kind::Folder)
                    nodes_ = std::make_shared<const Nodes>(inOrder(look->content->children()));
                look_ = std::move(look);
            } catch (const Cancelled&) {
            } catch (const std::exception& error) {
                error_ = error.what();
                logLine("Browse: " + error_);
            }
            ready_ = true;
        });
        // Most things are open in no time. Those come up complete, without "Opening" first.
        for (int i = 0; i < 20 && !ready_; i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (ready_ && look_) {
            shown_ = true;
            setContentView(view_ = makeContent());
        } else {
            auto* list = new brls::List();
            state_ = text("Opening");
            list->addView(state_);
            setContentView(view_ = list);
        }
    }
    /// The textures of a file that is open already, beginning with one of them.
    LookPage(LookPtr look, std::size_t first, Place place) : place_(std::move(place)), look_(std::move(look)), shown_(true)
    {
        prepare(look_->textures[first].name);
        ready_ = true;
        setContentView(view_ = new PictureView(*this, look_, first, place_));
    }
    ~LookPage() override
    {
        job_.cancel = true;
        if (thread_.joinable())
            thread_.join();
        ticker_->stop();
    }

    brls::AppletFrame& frame() override { return *this; }
    void describe(const std::string& title, const std::string& about, const std::string& footer) override
    {
        if (title != title_ || about != about_)
            fitted_ = false;
        title_ = title;
        about_ = about;
        setFooterText(footer);
    }
    void draw(NVGcontext* vg, int x, int y, unsigned width, unsigned height, brls::Style* style, brls::FrameContext* ctx) override
    {
        const float end = x + static_cast<float>(width) - style->AppletFrame.separatorSpacing - style->AppletFrame.footerTextSpacing;
        nvgFontFaceId(vg, ctx->fontStash->regular);
        if (!fitted_) { // The names of files can be longer than the page is wide.
            fitted_ = true;
            nvgFontSize(vg, style->AppletFrame.footerTextSize);
            const float taken = about_.empty() ? 0 : nvgTextBounds(vg, 0, 0, about_.c_str(), nullptr, nullptr) + 40;
            nvgFontSize(vg, style->AppletFrame.titleSize);
            const float room = end - x - style->AppletFrame.titleStart - taken;
            std::string title = title_;
            const auto wide = [&](const std::string& text) { return nvgTextBounds(vg, 0, 0, text.c_str(), nullptr, nullptr) > room; };
            if (wide(title)) {
                for (char last = 0; !title.empty() && wide(title + "\u2026");)
                    do { // Whole letters, not parts of them.
                        last = title.back();
                        title.pop_back();
                    } while ((last & 0xc0) == 0x80 && !title.empty());
                title += "\u2026";
            }
            setTitle(title);
        }
        Page::draw(vg, x, y, width, height, style, ctx);
        if (about_.empty())
            return;
        nvgFontSize(vg, style->AppletFrame.footerTextSize);
        nvgFontFaceId(vg, ctx->fontStash->regular);
        nvgFillColor(vg, a(ctx->theme->descriptionColor));
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgBeginPath(vg);
        nvgText(vg, end, y + style->AppletFrame.headerHeightRegular / 2 + style->AppletFrame.titleOffset, about_.c_str(), nullptr);
    }

private:
    void prepare(const std::string& title)
    {
        describe(title, "", "");
        registerAction("Back", brls::Key::B, always([this] {
            closing_ = true;
            job_.cancel = true;
            leave();
        }));
        ticker_ = new Ticker([this] { update(); });
        ticker_->start();
    }

    /// Only when the threads are done: waiting for them would freeze the picture.
    void leave()
    {
        if (left_)
            return;
        auto* content = dynamic_cast<Content*>(view_);
        const bool stopped = !content || content->stopped();
        if (!ready_ || !stopped) {
            if (state_)
                state_->setText("Stopping");
            return;
        }
        left_ = true;
        brls::Application::popView();
    }

    void update()
    {
        if (closing_)
            return leave();
        if (shown_)
            return;
        if (!ready_) {
            const std::string step = job_.current();
            state_->setText(step.empty() ? "Opening" : step);
            return;
        }
        shown_ = true;
        auto* old = view_;
        state_ = nullptr;
        setContentView(view_ = makeContent());
        brls::Application::giveFocus(this);
        rebuildHints();
        old->willDisappear(true);
        deleteLater(old);
    }

    brls::View* makeContent()
    {
        if (look_ && look_->kind == Look::Kind::Folder)
            return folderList();
        if (look_ && look_->kind == Look::Kind::Textures && look_->textures.size() > 1)
            return textureList();
        if (look_ && look_->kind == Look::Kind::Sound)
            return new SoundView(*this, look_, place_);
        if (look_ && look_->kind != Look::Kind::Unknown)
            return new PictureView(*this, look_, 0, place_);
        auto* list = new brls::List(1);
        if (look_)
            list->addView(text("YADT cannot show this kind of file yet." + (look_->about.empty() ? "" : "\n\n" + look_->about)));
        else
            list->addView(text("This did not work.\n\n" + error_));
        if (file_) {
            auto* item = new brls::ListItem("Save this file");
            item->setValue(sizeText(file_->size()), false, false);
            item->registerAction("Save", brls::Key::A, always([file = file_, path = place_.path] { savePicked(file, path); }));
            list->addView(item);
        }
        return list;
    }

    brls::List* folderList()
    {
        const bool top = place_.path.empty();
        const NodePtr folder = file_ ? Node::renamed(look_->content, file_->name() + " unpacked") : look_->content;
        Place inside { place_.path, place_.above, nodes_, 0 };
        inside.path.push_back(folder->name());
        inside.above.push_back(folder);
        const std::string missing = problemText(job_.problems(), std::string(console::Root) + "/yadt.log", 3);
        auto* list = new brls::List(top ? 1 : 2); // Not to save everything by pressing A too often.
        list->addView(text((top ? "A opens a folder, an archive, a texture, a picture or a sound. X saves anything to " + std::string(console::Root) + "/Files."
                                : pathText(inside.path)) + (missing.empty() ? "" : "\n\n" + missing)));
        if (!top) {
            auto* whole = new brls::ListItem("Save this whole folder");
            whole->setValue(std::to_string(nodes_->size()) + (nodes_->size() == 1 ? " entry" : " entries"), true, false);
            whole->registerAction("Save", brls::Key::A, always([folder, path = place_.path] { savePicked(folder, path); }));
            list->addView(whole);
        }
        auto entries = std::make_shared<Entries>();
        entries->count = nodes_->size();
        entries->path = inside.path;
        entries->name = [nodes = nodes_](std::size_t i) { return (*nodes)[i]->name(); };
        entries->item = [inside](std::size_t i) {
            Place place = inside;
            place.index = i;
            const NodePtr node = (*place.around)[i];
            auto* item = new brls::ListItem(node->name());
            item->setValue(node->isFolder() ? "Folder" : sizeText(node->size()), node->isFolder(), false);
            item->registerAction("Open", brls::Key::A, always([node, place] { open(node, place); }));
            item->registerAction("Save", brls::Key::X, always([node, path = place.path] { savePicked(node, path); }));
            return item;
        };
        addEntries(list, entries, 0, entries->count);
        if (nodes_->empty())
            list->addView(text("This folder is empty."));
        return list;
    }

    brls::List* textureList()
    {
        Path path = place_.path;
        path.push_back(file_->name() + " textures");
        const std::string count = std::to_string(look_->textures.size()) + " textures";
        auto* list = new brls::List(2);
        list->addView(text(pathText(place_.path) + " / " + file_->name() + "\nA shows a texture, X saves it as PNG."));
        auto* all = new brls::ListItem("Save all of them as PNG");
        all->setValue(count, true, false);
        all->registerAction("Save", brls::Key::A, always([look = look_, path, count] { saveAll(look, path, count); }));
        list->addView(all);
        auto entries = std::make_shared<Entries>();
        entries->count = look_->textures.size();
        entries->path = path;
        entries->name = [look = look_](std::size_t i) { return look->textures[i].name; };
        entries->item = [look = look_, path](std::size_t i) {
            const Texture& texture = look->textures[i];
            auto* item = new brls::ListItem(texture.name);
            item->setValue(yadt::describe(texture), false, false);
            item->registerAction("Show", brls::Key::A, always([look, path, i] { openPage(new LookPage(look, i, Place { path, {}, nullptr, 0 })); }));
            item->registerAction("Save", brls::Key::X, always([look, path, i] {
                saveToCard("Save " + look->textures[i].name, folderForPicked(path), [look, i](Job& job) {
                    job.say(look->textures[i].name);
                    return pngOf(look->textures[i], job);
                });
            }));
            return item;
        };
        addEntries(list, entries, 0, entries->count);
        return list;
    }

    static void saveAll(const LookPtr& look, const Path& path, const std::string& count)
    {
        runJob("Save " + count, [look, folder = std::string(console::Root) + "/" + folderForPicked(path)](Job& job) {
            CopyOptions options;
            options.verify = settings().verify;
            options.freeSpace = console::freeSpace;
            const u64 saved = saveTextures(look->textures, folder, options, job);
            return (job.problems().empty() ? "Done: " : "Done, but not everything could be read: ") + std::to_string(saved) + " textures\n" + folder;
        });
    }

    static void open(const NodePtr& node, const Place& place)
    {
        if (node->isFolder())
            openPage(new LookPage(node->name(), [node](Job&) { return folderLook(node); }, { place.path, place.above, nullptr, 0 }));
        else
            openPage(new LookPage(node->name(), [node, above = place.above](Job& job) { return lookInto(node, above, job); }, place, node));
    }

public:
    static Look folderLook(const NodePtr& folder)
    {
        Look look;
        look.kind = Look::Kind::Folder;
        look.content = folder;
        return look;
    }

private:
    Place place_; ///< Of this folder or file; its path does not have the name of the folder itself yet.
    NodePtr file_;
    brls::View* view_;
    brls::Label* state_ = nullptr; ///< Until the content is there.
    Job job_;
    std::thread thread_;
    std::atomic<bool> ready_ { false };
    LookPtr look_; ///< Of the thread, until `ready_`. The same for the next two.
    std::shared_ptr<const Nodes> nodes_;
    std::string error_;
    Ticker* ticker_;
    bool shown_ = false; ///< The content is there.
    bool closing_ = false, left_ = false;
    std::string title_, about_;
    bool fitted_ = false;
};

} // namespace

void browse(const std::string& title, std::function<NodePtr(Job&)> make)
{
    openPage(new LookPage(title, [make = std::move(make)](Job& job) { return LookPage::folderLook(make(job)); }, {}));
}

} // namespace yadt::ui
