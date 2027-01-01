// SPDX-License-Identifier: GPL-3.0-or-later
#include "games_tab.hpp"

#include "../console/extras.hpp"
#include "../console/nsd_contents.hpp"
#include "../console/session.hpp"
#include "../console/updates.hpp"
#include "../core/archive.hpp"
#include "../core/log.hpp"
#include "../core/nup.hpp"
#include "app.hpp"
#include "browse_page.hpp"
#include "even.hpp"

#include <deque>

namespace yadt::ui {

using console::Title;

namespace {

enum class Format { Folders, Image, Tar, Nsd, Nup };

const char* const InPieces = "\n\nThe SD card cannot hold files over 4 GiB, so it is in pieces. On the PC, python3 yadt.py join puts them together.";

/// What was picked in the window of a game.
struct Plan {
    Title title;
    console::Choice choice;
    Format format = Format::Folders;
};
using PlanPtr = std::shared_ptr<Plan>;

u32 versionOf(const Plan& plan) { return plan.choice.update ? std::max(plan.title.version, plan.title.updateVersion) : plan.title.version; }

void reportProblems(const GameContent& game, Job& job)
{
    for (const auto& problem : problemsOf(game))
        job.problem(problem);
    bool any = false;
    for (const auto& program : game.programs)
        any |= program.exefs || program.romfs || !program.control.empty();
    for (const auto& addOn : game.addOns)
        any |= addOn.romfs != nullptr;
    if (!any)
        throw Error("Nothing of this game can be read");
}

/// The dump that was picked, as one file or folder. `written`: for the SD card, where a TAR goes on
/// past a file that cannot be read.
NodePtr make(const Plan& plan, Job& job, bool written)
{
    const GameContent game = console::readGame(plan.title, plan.choice, job);
    reportProblems(game, job);
    FolderOptions options;
    options.romfsImage = plan.format == Format::Image;
    const NodePtr folder = folderOf(game, options);
    if (plan.format != Format::Tar)
        return folder;
    job.say("Listing the files");
    TarProblem problem;
    if (written)
        problem = [&job](const std::string& text) { job.problem(text); };
    return tarOf(folder->name() + ".tar", folder, folder->name(), &job.cancel, problem);
}

struct NupFile {
    std::string name;
    std::size_t program;
};
/// The format holds one program for each file, and only whole ones.
std::vector<NupFile> nupFiles(const GameContent& game)
{
    std::vector<NupFile> files;
    for (std::size_t i = 0; i < game.programs.size(); i++)
        if (!game.programs[i].partial)
            files.push_back({ dumpName(game.name, game.id, game.version), i });
    for (auto& file : files)
        file.name += (files.size() > 1 ? " " + game.programs[file.program].folder : "") + ".nup";
    return files;
}

std::string writeNups(const Plan& plan, Job& job)
{
    const GameContent game = console::readGame(plan.title, plan.choice, job);
    reportProblems(game, job);
    const std::string folder = std::string(console::Root) + "/Games";
    makeFolders(folder);
    std::string text;
    for (const auto& file : nupFiles(game)) {
        const std::string path = folder + "/" + file.name;
        OutputFile out(path + ".part", canHoldLargeFiles(folder) ? 0 : PieceSize);
        try {
            writeNup(out, packagesOf(game, file.program), "en-us", job);
            if (out.pieces().size() > 1)
                throw Error("This SD card cannot hold files over 4 GiB (FAT32). Choose folders instead");
            putInPlace(out, path);
        } catch (...) {
            discard(out);
            throw;
        }
        text += "\n" + path;
    }
    return "Done:" + text;
}

std::string writeNsdFile(const Plan& plan, Job& job)
{
    const NsdGame game = console::nsdOf(plan.title, plan.choice, job);
    NsdOptions options;
    options.threads = console::cores();
    options.verify = settings().verify;
    const NsdResult result = writeNsd(game, std::string(console::Root) + "/Games", options, job);
    std::string text = "Done: " + sizeText(result.size) + "\n" + result.path;
    for (const auto& note : result.notes)
        text += "\n\n" + note;
    return text + (result.split ? InPieces : "");
}

NodePtr nupFolder(const Plan& plan, Job& job)
{
    const GameContent game = console::readGame(plan.title, plan.choice, job);
    reportProblems(game, job);
    Nodes files;
    for (const auto& file : nupFiles(game))
        files.push_back(nupOf(file.name, packagesOf(game, file.program), "en-us", job));
    return Node::folder("NUP", std::move(files));
}

/// Mods would get into the dump, so ask before.
void unlessModded(const Plan& plan, std::function<void()> go)
{
    const auto mods = console::modsOf(plan.title.id);
    if (mods.empty())
        return go();
    std::string text = "There are mods for this game. kaiHEN lays them over the game's own files, so they can end up in the dump:\n";
    for (const auto& mod : mods)
        text += "\n" + mod;
    askFirst(text + "\n\nTo dump the unchanged game, move these away first.", std::move(go));
}

void startNsd(const PlanPtr& plan, bool usb, bool network)
{
    if (usb || network)
        return showDialog("An NSD has to be made on the SD card first: choose \"Save to the SD card\". After that, the PC finds it under \"Connections\", in \"On the SD card\".");
    const auto write = [](const Plan& plan) { runJob("Dump " + plan.title.name, [plan](Job& job) { return writeNsdFile(plan, job); }); };
    if (!plan->choice.update || !plan->title.updateVersion || console::canJoin(plan->title))
        return write(*plan);
    askWhich("An NSD is always complete, and the console puts the data of game and update together only while the game runs.\n\n"
             "For all of it, start kaiHEN through this very game, and YADT from there. Or save the game without its update now?",
        { { "Cancel", nullptr }, { "Without update", [plan, write] {
             Plan old = *plan;
             old.choice.update = false;
             write(old);
         } } });
}

void start(const PlanPtr& plan, bool usb, bool network)
{
    if (plan->format == Format::Nsd)
        return startNsd(plan, usb, network);
    const auto go = [plan, usb, network] {
        const std::string name = plan->title.name;
        if (usb || network) {
            ShareRequest request;
            request.title = "Share " + name;
            request.usb = usb;
            request.network = network;
            request.make = [plan](Job& job) {
                const NodePtr node = plan->format == Format::Nup ? nupFolder(*plan, job) : make(*plan, job, false);
                return Node::folder("YADT", node->isFolder() && plan->format == Format::Nup ? node->children() : Nodes { node });
            };
            share(std::move(request));
        } else if (plan->format == Format::Nup)
            runJob("Dump " + name, [plan](Job& job) { return writeNups(*plan, job); });
        else
            saveToCard("Dump " + name, "Games", [plan](Job& job) { return make(*plan, job, true); }, Pack::Never);
    };
    unlessModded(*plan, [plan, go] { plan->format == Format::Nup ? askFirst(NupWarning, go) : go(); });
}

brls::ListItem* action(const std::string& name, const std::string& description, std::function<void()> run)
{
    auto* item = new brls::ListItem(name, description);
    item->registerAction("OK", brls::Key::A, [run] {
        run();
        return true;
    });
    return item;
}

brls::View* whatTab(const PlanPtr& plan)
{
    auto* list = new brls::List();
    const Title& title = plan->title;
    if (title.updateVersion) {
        auto* update = new brls::ToggleListItem("With update v" + std::to_string(title.updateVersion), true,
            console::canJoin(title) ? "Off: the game as it was at first, v" + std::to_string(title.version) + "."
                                    : "Now: the whole base game, and next to it the update's program files, icons and texts. The console gives out the updated data only when kaiHEN and YADT are started through this game.",
            "Yes", "No");
        update->getClickEvent()->subscribe([plan, update](brls::View*) { plan->choice.update = update->getToggleState(); });
        list->addView(update);
    }
    if (!title.addOns.empty()) {
        auto* addOns = new brls::ToggleListItem("With DLC", true, std::to_string(title.addOns.size()) + " installed.", "Yes", "No");
        addOns->getClickEvent()->subscribe([plan, addOns](brls::View*) { plan->choice.addOns = addOns->getToggleState(); });
        list->addView(addOns);
    }
    const auto programs = console::programsOf(title);
    if (programs.size() > 1) {
        list->addView(new brls::Header("Parts of this game"));
        // An empty choice means all, so all are named here.
        for (const auto& program : programs)
            plan->choice.programs.insert(program.first);
        for (const auto& program : programs) {
            auto* item = new brls::ToggleListItem(program.second, true, titleId(program.first), "Yes", "No");
            item->getClickEvent()->subscribe([plan, item, id = program.first](brls::View*) {
                if (item->getToggleState())
                    plan->choice.programs.insert(id);
                else
                    plan->choice.programs.erase(id);
            });
            list->addView(item);
        }
    }
    list->addView(action("Check what can be read", "Opens every part without saving anything.", [plan] {
        runJob("Check " + plan->title.name, [plan](Job& job) {
            const GameContent game = console::readGame(plan->title, plan->choice, job);
            std::string text = game.programs.empty() ? "" : "Data from the " + game.programs[0].source + ".\n";
            for (const auto& program : game.programs)
                text += "\n" + (program.label.empty() ? std::string("Game") : program.label) + ": exefs " + (program.exefs ? "yes" : "NO") + ", romfs "
                    + (program.romfs ? "yes" : "NO") + ", icon and name " + (program.control.empty() ? "NO" : "yes");
            for (const auto& problem : problemsOf(game))
                job.problem(problem);
            return text;
        });
    }));
    return list;
}

brls::View* formatTab(const PlanPtr& plan)
{
    auto* list = new brls::List();
    const auto items = std::make_shared<std::vector<brls::ListItem*>>();
    const struct {
        Format format;
        const char *name, *description;
    } formats[] = {
        { Format::Folders, "Folders", "All files as they are in the game, with NACP and icons. Best for mods and translations." },
        { Format::Tar, "TAR", "The same in one file. Faster with games that have many small files." },
        { Format::Image, "Folders, with romfs.bin", "The game's data as the one file that emulators and tools take." },
        { Format::Nsd, "NSD", "All of the game in one compressed file: every program, exactly as it was. The update takes little room. By Ben216k, and still new, so few tools read it." },
        { Format::Nup, "NUP (not recommended)", NupWarning },
    };
    for (const auto& entry : formats) {
        auto* item = new brls::ListItem(entry.name, entry.description);
        item->setChecked(plan->format == entry.format);
        item->registerAction("Choose", brls::Key::A, [plan, items, item, format = entry.format] {
            plan->format = format;
            for (auto* other : *items)
                other->setChecked(other == item);
            return true;
        });
        items->push_back(item);
        list->addView(item);
    }
    return list;
}

brls::View* startTab(const PlanPtr& plan)
{
    auto* list = new brls::List();
    const auto ready = [plan](std::function<void()> run) {
        return [plan, run] {
            if (console::programsOf(plan->title).size() > 1 && plan->choice.programs.empty())
                showDialog("Choose at least one part of the game first.");
            else
                run();
        };
    };
    list->addView(action("Save to the SD card", std::string("Goes to ") + console::Root + "/Games.", ready([plan] { start(plan, false, false); })));
    list->addView(action("Send over USB", "The PC sees the dump like files on a phone.", ready([plan] { start(plan, true, false); })));
    list->addView(action("Send over WiFi or LAN", "For a browser, an FTP program or yadt.py.", ready([plan] { start(plan, false, true); })));
    list->addView(action("Look into the game", "Folder by folder: see its textures, hear its sounds, and save single files.", ready([plan] {
        unlessModded(*plan, [plan] {
            Plan folders = *plan;
            folders.format = Format::Folders;
            browse(plan->title.name, [folders](Job& job) { return make(folders, job, true); });
        });
    })));
    return list;
}

brls::View* encryptedTab(const PlanPtr& plan)
{
    auto* list = new brls::List();
    if (plan->title.updateVersion) {
        list->addView(action("Update as NSP", "The encrypted update, saved to the SD card, exactly as Nintendo made it. It can be installed again later.", [plan] {
            saveToCard("Save the update of " + plan->title.name, "Updates", [plan](Job&) { return encryptedUpdate(plan->title); });
        }));
        list->addView(action("Update as NSP over USB", "The same without the SD card. Over WiFi or LAN: \"Connections\".", [plan] {
            ShareRequest request;
            request.title = "Share the update of " + plan->title.name;
            request.usb = true;
            request.network = false;
            request.make = [plan](Job&) { return Node::folder("YADT", Nodes { encryptedUpdate(plan->title) }); };
            share(std::move(request));
        }));
    } else
        list->addView(new brls::Label(brls::LabelStyle::DESCRIPTION, "No update of this game is installed.", true));
    const auto encrypted = [plan, list](const std::string& name, const std::string& description, bool nsp) {
        list->addView(action(name, description, [plan, nsp] {
            askFirst("The game, its update and DLC in encrypted form, as the console stores them, without a licence (ticket). Nobody has tried this on a Switch 2 yet. "
                     "If the console refuses, YADT says so and nothing is saved.", [plan, nsp] {
                saveToCard("Encrypted files of " + plan->title.name, "Games", [plan, nsp](Job& job) { return console::encryptedGame(plan->title, plan->choice, nsp, job); }, Pack::Never);
            });
        }));
    };
    encrypted("Game as NSP (experimental)", "What you chose under \"What\", one NSP for each.", true);
    encrypted("Game as NCAs (experimental)", "The same as single files, each checked against its ID.", false);
    list->addView(action("Save data", "Of all users, as files. YADT only reads it.", [plan] {
        askFirst("Save data is personal. Do not share it with others.", [plan] {
            saveToCard("Save data of " + plan->title.name, "Extras", [plan](Job&) {
                const auto saves = console::savesOf(plan->title.id, plan->title.name);
                if (!saves)
                    throw Error("This game has no save data on the console");
                return saves;
            });
        });
    }));
    return list;
}

void openGame(const Title& title)
{
    const auto plan = std::make_shared<Plan>();
    plan->title = title;
    plan->title.icon.clear();
    auto* tabs = new brls::TabFrame(); // It fades with its window.
    tabs->addTab("What", whatTab(plan));
    tabs->addTab("Format", formatTab(plan));
    tabs->addTab("Start", startTab(plan));
    tabs->addSeparator();
    tabs->addTab("Encrypted, saves", encryptedTab(plan));
    openWindow(tabs, title.name, titleId(title.id), "v" + std::to_string(versionOf(*plan)));
}

std::function<bool()> opener(const Title& title)
{
    const auto slim = std::make_shared<Title>(title);
    slim->icon.clear();
    return [slim] {
        openGame(*slim);
        return true;
    };
}

constexpr std::size_t Columns = 4;

/// A game in the grid: its icon with the name below.
class Tile : public brls::View {
public:
    static constexpr unsigned Size = 150, Text = 30;
    Tile(const Title& title, std::size_t column, std::shared_ptr<std::size_t> current)
        : label_(brls::LabelStyle::DESCRIPTION, title.name), column_(column), current_(std::move(current))
    {
        setWidth(Size);
        setHeight(Size + Text);
        label_.setParent(this);
        if (!title.icon.empty()) {
            icon_.setParent(this);
            icon_.setImage(const_cast<unsigned char*>(title.icon.data()), title.icon.size());
            icon_.setScaleType(brls::ImageScaleType::SCALE);
        }
        registerAction("Dump", brls::Key::A, opener(title));
    }
    brls::View* getDefaultFocus() override { return this; }
    void onFocusGained() override
    {
        View::onFocusGained();
        *current_ = column_;
        label_.startTickerAnimation();
    }
    void onFocusLost() override
    {
        View::onFocusLost();
        label_.stopTickerAnimation();
    }
    void layout(NVGcontext*, brls::Style*, brls::FontStash*) override
    {
        icon_.setBoundaries(getX(), getY(), Size, Size);
        icon_.invalidate();
        label_.setBoundaries(getX() + 4, getY() + Size, Size - 8, Text);
        label_.invalidate();
    }
    void draw(NVGcontext*, int, int, unsigned, unsigned, brls::Style*, brls::FrameContext* ctx) override
    {
        icon_.frame(ctx);
        label_.frame(ctx);
    }
private:
    brls::Image icon_;
    brls::Label label_;
    std::size_t column_;
    std::shared_ptr<std::size_t> current_;
};

/// Up and down stay in the same column.
class Row : public brls::BoxLayout {
public:
    explicit Row(std::shared_ptr<std::size_t> column) : BoxLayout(brls::BoxLayoutOrientation::HORIZONTAL), column_(std::move(column))
    {
        setHeight(Tile::Size + Tile::Text);
        setSpacing(22);
    }
    brls::View* getDefaultFocus() override { return children.empty() ? nullptr : children[std::min(*column_, children.size() - 1)]->view; }
private:
    std::shared_ptr<std::size_t> column_;
};

} // namespace

brls::View* gamesTab(const std::vector<Title>& titles)
{
    auto* list = new brls::List();
    if (titles.empty())
        list->addView(new brls::Label(brls::LabelStyle::REGULAR, "No games found.", true));
    if (settings().grid) {
        const auto column = std::make_shared<std::size_t>(0);
        for (std::size_t start = 0; start < titles.size(); start += Columns) {
            auto* row = new Row(column);
            for (std::size_t i = start; i < titles.size() && i < start + Columns; i++)
                row->addView(new Tile(titles[i], i - start, column));
            list->addView(row);
        }
        return list;
    }
    for (const auto& title : titles) {
        std::string details = titleId(title.id) + "        v" + std::to_string(std::max(title.version, title.updateVersion));
        if (!title.addOns.empty())
            details += "        " + std::to_string(title.addOns.size()) + " DLC";
        if (title.cartridge)
            details += "        Cartridge";
        auto* item = new brls::ListItem(title.name, "", details);
        if (!title.icon.empty())
            item->setThumbnail(const_cast<unsigned char*>(title.icon.data()), title.icon.size());
        item->registerAction("Dump", brls::Key::A, opener(title));
        list->addView(item);
    }
    return list;
}

std::string gameName(const Title& title)
{
    if (!title.updateVersion || console::canJoin(title))
        return dumpName(title.name, title.id, std::max(title.version, title.updateVersion));
    return dumpName(title.name, title.id, title.version, title.updateVersion);
}

NodePtr gameFolder(const Title& title, const console::Choice& choice, Job& job)
{
    Plan plan;
    plan.title = title;
    plan.choice = choice;
    return make(plan, job, true);
}

NodePtr encryptedUpdate(const Title& title)
{
    return sharedUpdate(console::installedUpdate(title.id, title.name), console::connectToSystem(title.id));
}

NodePtr allGames(const std::vector<Title>& titles)
{
    // Opening a game takes a while, and the PC asks for its files one by one. A few open games stay
    // open; all of them would be too many for the console's memory.
    struct Recent {
        std::mutex mutex;
        std::deque<std::pair<u64, Nodes>> games;
    };
    const auto recent = std::make_shared<Recent>();
    Nodes folders;
    for (const auto& title : titles) {
        Title slim = title;
        slim.icon.clear();
        folders.push_back(Node::folder(gameName(title), [slim, recent] {
            const std::lock_guard<std::mutex> lock(recent->mutex);
            for (const auto& game : recent->games)
                if (game.first == slim.id)
                    return game.second;
            Job job;
            const GameContent game = console::readGame(slim, {}, job);
            for (const auto& problem : problemsOf(game))
                logLine(slim.name + ": " + problem);
            Nodes parts = folderOf(game, {})->children();
            if (slim.updateVersion) {
                try {
                    parts.push_back(Node::folder("encrypted update", Nodes { encryptedUpdate(slim) }));
                } catch (const Error& error) {
                    logLine(slim.name + ": " + error.what());
                }
            }
            recent->games.emplace_front(slim.id, parts);
            if (recent->games.size() > 3)
                recent->games.pop_back();
            return parts;
        }, false));
    }
    return Node::folder("Games", std::move(folders));
}

} // namespace yadt::ui
