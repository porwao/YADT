// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse_page.hpp"

#include "../console/session.hpp"
#include "../core/browse.hpp"
#include "../core/log.hpp"
#include "app.hpp"
#include "progress_page.hpp"

#include <thread>

namespace yadt::ui {

namespace {

/// Where a page is: the names from the top on.
using Path = std::vector<std::string>;

std::string pathText(const Path& path)
{
    std::string text;
    for (const auto& name : path)
        text += (text.empty() ? "" : " / ") + name;
    return text;
}

brls::Label* text(const std::string& content) { return new brls::Label(brls::LabelStyle::DESCRIPTION, content, true); }

void save(const NodePtr& node, const Path& folder)
{
    saveToCard("Save " + node->name(), folderForPicked(folder), [node](Job&) { return node; });
}

void openFolder(const NodePtr& folder, const Path& above);
void openGroup(std::shared_ptr<const Nodes> nodes, std::size_t first, std::size_t last, const Path& path);

/// The entries from `first` to before `last`, or groups of them if they are too many for one list.
void addEntries(brls::List* list, const std::shared_ptr<const Nodes>& nodes, std::size_t first, std::size_t last, const Path& path)
{
    const auto groups = groupsOf(last - first);
    for (const auto& group : groups) {
        const std::size_t from = first + group.first, to = first + group.second;
        auto* item = new brls::ListItem((*nodes)[from]->name(), "", "to " + (*nodes)[to - 1]->name());
        item->setValue(std::to_string(to - from) + " entries", true, false);
        item->registerAction("Open", brls::Key::A, [nodes, from, to, path] {
            openGroup(nodes, from, to, path);
            return true;
        });
        list->addView(item);
    }
    for (std::size_t i = first; groups.empty() && i < last; i++) {
        const NodePtr node = (*nodes)[i];
        auto* item = new brls::ListItem(node->name());
        const auto saveIt = [node, path] {
            save(node, path);
            return true;
        };
        if (node->isFolder()) {
            item->setValue("Folder", true, false);
            item->registerAction("Open", brls::Key::A, [node, path] {
                openFolder(node, path);
                return true;
            });
            item->registerAction("Save folder", brls::Key::X, saveIt);
        } else {
            item->setValue(sizeText(node->size()), false, false);
            item->registerAction("Save", brls::Key::A, saveIt);
        }
        list->addView(item);
    }
}

brls::AppletFrame* newPage(const std::string& title)
{
    auto* page = new Even<brls::AppletFrame>(true, true);
    page->setTitle(title);
    page->setIcon("romfs:/gui_icon.png");
    return page;
}

void openGroup(std::shared_ptr<const Nodes> nodes, std::size_t first, std::size_t last, const Path& path)
{
    auto* page = newPage(path.back());
    auto* list = new brls::List();
    list->addView(text(pathText(path) + "\nEntries " + std::to_string(first + 1) + " to " + std::to_string(last) + " of " + std::to_string(nodes->size())));
    addEntries(list, nodes, first, last, path);
    page->setContentView(list);
    page->registerAction("Back", brls::Key::B, [] {
        brls::Application::popView();
        return true;
    });
    openPage(page);
}

/// A folder. It is listed in a thread, because the console can take a while for that.
class FolderPage : public Even<brls::AppletFrame> {
public:
    /// `above` is empty for the top, which cannot be saved as a whole: that is a normal dump.
    FolderPage(const std::string& title, std::function<NodePtr(Job&)> make, Path above) : Even(true, true), path_(std::move(above))
    {
        setTitle(title);
        setIcon("romfs:/gui_icon.png");
        registerAction("Back", brls::Key::B, [this] {
            closing_ = true;
            job_.cancel = true;
            leave();
            return true;
        });
        thread_ = std::thread([this, make = std::move(make)] {
            try {
                folder_ = make(job_);
                nodes_ = std::make_shared<const Nodes>(inOrder(folder_->children()));
            } catch (const Cancelled&) {
            } catch (const std::exception& error) {
                error_ = error.what();
                logLine("Browse: " + error_);
            }
            ready_ = true;
        });
        // Most folders are listed in no time. Those come up complete, without "Opening" first.
        for (int i = 0; i < 20 && !ready_; i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (ready_ && nodes_) {
            shown_ = true;
            list_ = entries();
        } else {
            list_ = new brls::List();
            state_ = text("Opening");
            list_->addView(state_);
        }
        setContentView(list_);
        ticker_ = new Ticker([this] { update(); });
        ticker_->start();
    }
    ~FolderPage() override
    {
        job_.cancel = true;
        thread_.join();
        ticker_->stop();
    }

private:
    /// Only when the thread is done: waiting for it would freeze the picture.
    void leave()
    {
        if (left_)
            return;
        if (!ready_) {
            state_->setText("Stopping"); // There is one: only a listed folder has none.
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
        if (!nodes_) {
            state_->setText("This did not work.\n\n" + error_);
            return;
        }
        auto* old = list_;
        list_ = entries();
        state_ = nullptr;
        setContentView(list_);
        brls::Application::giveFocus(list_->getDefaultFocus());
        old->willDisappear(true);
        delete old;
    }

    brls::List* entries()
    {
        const bool top = path_.empty();
        path_.push_back(folder_->name());
        const std::string missing = problemText(job_.problems(), std::string(console::Root) + "/yadt.log", 3);
        const std::size_t first = top ? 1 : 2; // Not to save everything by pressing A too often.
        auto* list = new brls::List(first);
        list->addView(text((top ? "A opens a folder or saves a file, X saves a whole folder. They go to " + std::string(console::Root) + "/Files."
                                : pathText(path_)) + (missing.empty() ? "" : "\n\n" + missing)));
        if (!top) {
            auto* whole = new brls::ListItem("Save this whole folder");
            whole->setValue(std::to_string(nodes_->size()) + (nodes_->size() == 1 ? " entry" : " entries"), true, false);
            whole->registerAction("Save", brls::Key::A, [folder = folder_, above = Path(path_.begin(), path_.end() - 1)] {
                save(folder, above);
                return true;
            });
            list->addView(whole);
        }
        addEntries(list, nodes_, 0, nodes_->size(), path_);
        if (nodes_->empty())
            list->addView(text("This folder is empty."));
        return list;
    }

    Path path_;
    brls::List* list_;
    brls::Label* state_ = nullptr; ///< Until the folder is shown.
    Job job_;
    std::thread thread_;
    std::atomic<bool> ready_ { false };
    NodePtr folder_; ///< Of the thread, until `ready_`. The same for the next two.
    std::shared_ptr<const Nodes> nodes_;
    std::string error_;
    Ticker* ticker_;
    bool shown_ = false, closing_ = false, left_ = false;
};

void openFolder(const NodePtr& folder, const Path& above)
{
    openPage(new FolderPage(folder->name(), [folder](Job&) { return folder; }, above));
}

} // namespace

void browse(const std::string& title, std::function<NodePtr(Job&)> make) { openPage(new FolderPage(title, std::move(make), {})); }

} // namespace yadt::ui
