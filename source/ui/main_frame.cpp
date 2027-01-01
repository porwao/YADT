// SPDX-License-Identifier: GPL-3.0-or-later
#include "main_frame.hpp"

#include "../console/extras.hpp"
#include "../console/firmware.hpp"
#include "../console/nand.hpp"
#include "../console/session.hpp"
#include "../core/disk.hpp"
#include "app.hpp"
#include "browse_page.hpp"
#include "games_tab.hpp"
#include "links_page.hpp"
#include "yolo_tab.hpp"

namespace yadt::ui {

namespace {

const char* const NandWarning = "This has your console's own keys and calibration data, and personal data. Keep it for yourself and never upload it anywhere.\n\n"
                                "YADT only reads the NAND. It cannot write to it, so it cannot restore a dump either.";

brls::ListItem* action(const std::string& name, const std::string& description, std::function<void()> run)
{
    auto* item = new brls::ListItem(name, description);
    item->registerAction("OK", brls::Key::A, [run] {
        run();
        return true;
    });
    return item;
}

brls::Label* text(const std::string& content) { return new brls::Label(brls::LabelStyle::DESCRIPTION, content, true); }

brls::View* aboutText()
{
    auto* list = new brls::List();
    auto* name = new brls::Label(brls::LabelStyle::REGULAR, "YADT - Yet Another Dumper Tool", true);
    name->setHorizontalAlign(NVG_ALIGN_CENTER);
    list->addView(name);
    list->addView(text("Dumps your games, updates, DLC, firmware, NAND and more from a Switch 2 with kaiHEN or OkaiHEN. YADT only reads. The one exception is an update "
                       "that you choose to install, and the console's own system does that.\n\nOnly dump what you own, and do not share it.\n\nVersion " APP_VERSION ", developed by Seight"));
    list->addView(new brls::Header("Thanks to"));
    list->addView(text("borealis and the Locale Switcher (interface), cheeky-nands by ave (NAND), ShareBridge by Cristonimus (updates), OunceMTP (USB), "
                       "NSD by Ben216k (NSD format), nup by a55uka (NUP format), tegra_slopemu and Ozone by Malev0, All That Is Kept There by Critical Thinking Horizon and ns2-fwftp by onijuiku (the Switch 2's services), Switch Toolbox and BntxLibrary by KillzXGaming, BNTX Extractor by AboodXD, tegra_swizzle by ScanMountGoat, bcdec, android_astc_decomp and stb_image (textures), Mbed TLS and Mozilla's certificate list (downloads), and KaiDump, whose ideas are in here everywhere.\n\nLicense: GPL-3.0"));
    return list;
}

NodePtr wholeFirmware(Job& job)
{
    job.say("Listing the firmware");
    const NodePtr encrypted = console::firmwareFolder(job);
    return Node::folder(encrypted->name() + " complete", Nodes { encrypted, console::systemDataFolder(), console::systemProgramsFolder() });
}

void addFirmware(brls::List* list)
{
    list->addView(new brls::Header("Firmware"));
    const std::string version = console::firmwareVersion();
    list->addView(text("Installed firmware: " + (version.empty() ? "unknown" : version) + ". It belongs to Nintendo and can have certificates in it, so keep a dump for yourself."));
    list->addView(action("Save the firmware", "All files of the installed firmware as encrypted NCAs, each checked against its ID.", [] {
        saveToCard("Save the firmware", "Firmware", [](Job& job) {
            job.say("Listing the firmware");
            return console::firmwareFolder(job);
        });
    }));
    list->addView(action("Save the system data, decrypted", "Fonts, pictures, sounds and other data of the firmware as files.", [] {
        saveToCard("Save the system data", "Firmware", [](Job&) { return console::systemDataFolder(); });
    }));
    list->addView(action("Save the system programs, decrypted", "Program files (exefs) and data (romfs) of the HOME Menu, the settings and all others.", [] {
        saveToCard("Save the system programs", "Firmware", [](Job&) { return console::systemProgramsFolder(); });
    }));
    list->addView(action("Save all of it in one TAR file", "The three above together. By far the fastest: an SD card takes long for many small files.", [] {
        saveToCard("Save all of the firmware", "Firmware", wholeFirmware, Pack::Always);
    }));
    list->addView(action("Save the system sounds as WAV", "All sounds of the HOME Menu, the settings and the system's other apps, with their names.", [] {
        saveToCard("Save the system sounds", "Firmware", console::systemSounds);
    }));
    list->addView(action("Look into the firmware", "Folder by folder: see textures, hear sounds, and save single files.", [] {
        browse("Firmware", [](Job&) { return Node::folder("Firmware", Nodes { console::systemDataFolder(), console::systemProgramsFolder() }); });
    }));
    list->addView(action("Send the firmware over USB, WiFi or LAN", "All of the above, without the SD card.", [] {
        ShareRequest request;
        request.title = "Share the firmware";
        request.usb = true;
        request.make = [](Job& job) { return Node::renamed(wholeFirmware(job), "YADT"); };
        share(std::move(request));
    }));
}

void saveNand(bool everything)
{
    askFirst(NandWarning, [everything] {
        saveToCard("NAND", "", [everything](Job& job) {
            job.say("Looking for partitions");
            Nodes images;
            for (const auto& partition : console::findPartitions(job))
                if (partition.image && (everything || console::isWholeStorage(partition.id)))
                    images.push_back(partition.image);
            if (images.empty())
                throw Error("No partition can be read");
            return Node::folder("NAND", std::move(images));
        });
    });
}

void shareNand(bool usb)
{
    askFirst(NandWarning, [usb] {
        ShareRequest request;
        request.title = "Share the NAND";
        request.usb = usb;
        request.network = !usb;
        Job job;
        if (!usb)
            request.partitions = console::findPartitions(job);
        request.make = [](Job& job) {
            Nodes images;
            for (const auto& partition : console::findPartitions(job))
                if (partition.image)
                    images.push_back(partition.image);
            return Node::folder("YADT", Nodes { Node::folder("NAND", std::move(images)) });
        };
        share(std::move(request));
    });
}

/// Partitions as files: all of them, or the one with this number.
brls::ListItem* saveFiles(const std::string& name, const std::string& description, int only = -1)
{
    return action(name, description, [name, only] {
        askFirst(NandWarning, [name, only] { saveToCard(name, "NAND", [only](Job& job) { return console::nandFiles(job, only); }); });
    });
}

void addNand(brls::List* list)
{
    list->addView(new brls::Header("NAND, decrypted"));
    list->addView(text("The console's internal storage as files, decrypted by the console itself. What the console is using at the moment, such as open system saves, "
                       "stays locked. Installed games and the firmware's files are in there too, and those have an encryption of their own."));
    list->addView(action("Look into the NAND", "Folder by folder, read-only, to save single files.", [] {
        askFirst(NandWarning, [] { browse("NAND", [](Job& job) { return console::nandFiles(job); }); });
    }));
    list->addView(saveFiles("Save all of it as files", "Every partition below, each in a folder of its own. Can be as large as all installed games."));
    list->addView(saveFiles("Save only the system partition", "SYSTEM: the installed firmware, settings and system saves.", 31));
    list->addView(saveFiles("Save only the user partition", "USER: installed games, saves and the album in the console.", 30));
    list->addView(saveFiles("Save only the calibration files", "PRODINFOF.", 28));
    list->addView(saveFiles("Save only the safe mode partition", "SAFE: what the console starts when something is wrong.", 29));
    list->addView(new brls::Header("NAND, raw"));
    list->addView(text("Exact copies of the internal storage. A full copy is as large as the storage itself, 256 GB, so it fits only on a PC or a large card."));
    list->addView(action("Send over WiFi or LAN", "With checksums, and resuming after a break. Best with yadt.py.", [] { shareNand(false); }));
    list->addView(action("Send over USB", "The partitions show up as files on the PC.", [] { shareNand(true); }));
    list->addView(action("Save the full copy to the SD card", "The two boot partitions and the user data, which hold everything else.", [] { saveNand(false); }));
    list->addView(action("Save every readable partition", "Also those that are inside the others.", [] { saveNand(true); }));
    list->addView(action("List the partitions", "What this console lets YADT read.", [] {
        runJob("Partitions", [](Job& job) {
            std::string lines;
            for (const auto& partition : console::findPartitions(job))
                lines += std::to_string(partition.id) + "  " + partition.name + "  "
                    + (partition.image ? sizeText(partition.size) : "locked, " + resultText(partition.result)) + "\n";
            lines += "\nAs files:\n";
            for (const auto& partition : console::findFilePartitions())
                lines += std::to_string(partition.id) + "  " + partition.name + "  " + (partition.files ? "opens" : "locked, " + resultText(partition.result)) + "\n";
            return lines;
        });
    }));
}

brls::View* systemTab()
{
    auto* list = new brls::List();
    addFirmware(list);
    addNand(list);
    return list;
}

brls::View* filesTab()
{
    auto* list = new brls::List();
    list->addView(new brls::Header("Downloads"));
    list->addView(text("Files from the internet, straight to the SD card into " + downloadFolder() + ". This needs the link of the file itself, as YADT is no browser. "
                       "It contacts only the servers that a link leads to."));
    list->addView(action("Download links, and keep bookmarks", "Type a link, or choose one that you have kept. Bookmarks can be changed at any time.", openLinks));
    list->addView(action("Look into the downloads", "What is there so far, with textures and sounds.", [] {
        browse("Downloads", [](Job&) {
            const auto folder = diskNode("Downloads", downloadFolder());
            return folder ? folder : Node::folder("Downloads", Nodes());
        });
    }));
    list->addView(new brls::Header("Saved updates"));
    list->addView(text(std::string("Saved updates can be installed again, for example after the console was reset. Put them into ") + console::Root
        + "/Updates, or send them from the PC while YADT shares.\n\nTo save an update, open the game and choose \"Encrypted, saves\"."));
    bool any = false;
    for (const char* folder : { "Updates", "updates-to-install" }) {
        const auto node = diskNode(folder, std::string(console::Root) + "/" + folder);
        if (!node || !node->isFolder())
            continue;
        for (const auto& file : node->children()) {
            if (file->isFolder() || file->name().size() < 5 || file->name().compare(file->name().size() - 4, 4, ".nsp"))
                continue;
            any = true;
            const std::string path = std::string(console::Root) + "/" + folder + "/" + file->name();
            auto* item = new brls::ListItem(file->name(), "", sizeText(file->size()));
            item->registerAction("Install", brls::Key::A, [path] {
                offerInstall(path);
                return true;
            });
            list->addView(item);
        }
    }
    if (!any)
        list->addView(text("No saved updates."));
    return list;
}

brls::View* extrasTab()
{
    auto* list = new brls::List();
    for (const auto& extra : console::listExtras())
        list->addView(action(extra.name, extra.description, [extra] {
            const auto go = [extra] { saveToCard(extra.name, "Extras", extra.open); };
            extra.warning.empty() ? go() : askFirst(extra.warning, go);
        }));
    return list;
}

void shareEverything(const std::vector<console::Title>& titles, bool usb)
{
    ShareRequest request;
    request.title = "Share everything";
    request.usb = usb;
    request.network = !usb;
    request.make = [titles](Job& job) {
        Nodes top = { allGames(titles) };
        try {
            top.push_back(console::firmwareFolder(job));
        } catch (const Error&) { // The list of files can be out of reach while the games are not.
        }
        Nodes extras;
        for (const auto& extra : console::listExtras())
            if (extra.warning.empty())
                extras.push_back(Node::folder(extra.name, [extra] {
                    Job job;
                    const NodePtr node = extra.open(job);
                    return node->isFolder() ? node->children() : Nodes { node };
                }));
        top.push_back(Node::folder("Extras", std::move(extras)));
        if (const auto saved = diskNode("On the SD card", console::Root))
            top.push_back(saved);
        return Node::folder("YADT", std::move(top));
    };
    share(std::move(request));
}

brls::View* connectionsTab(const std::vector<console::Title>& titles)
{
    auto* list = new brls::List();
    list->addView(text("The PC can look through everything on the console and copy what it wants. Nothing is read before it is copied. "
                       "Save data, the cartridge and the NAND are left out here."));
    list->addView(action("Share everything over USB", "Windows, macOS and Linux show the console like a phone.", [titles] { shareEverything(titles, true); }));
    list->addView(action("Share everything over WiFi or LAN", "For a browser, an FTP program or yadt.py.", [titles] { shareEverything(titles, false); }));
    return list;
}

brls::View* settingsTab()
{
    auto* list = new brls::List();
    const auto add = [list](const std::string& name, bool Settings::* value, const std::string& description) {
        auto* item = new brls::ToggleListItem(name, settings().*value, description, "On", "Off");
        item->getClickEvent()->subscribe([item, value](brls::View*) {
            settings().*value = item->getToggleState();
            settings().save();
        });
        list->addView(item);
    };
    add("Games as icons", &Settings::grid, "Instead of a list. Press Y to see the change.");
    add("Folders as TAR", &Settings::tar, "Packs the firmware, extras, NAND files and a YOLO Dump into TAR files. Much faster with many small files; the PC unpacks them. For a single game, its own format counts.");
    add("Check after writing", &Settings::verify, "Reads every file back from the SD card and compares it. Takes about twice as long.");
    add("Write checksums", &Settings::checksums, "Adds the SHA-256 of every file to a dump.");
    add("Code for the network", &Settings::code, "Only who has the code on the console's screen can connect. The NAND scripts of cheeky-nands know no code, so they need this off. Do that in your own network only.");
    add("Take updates from the PC", &Settings::receive, "While YADT shares, the PC can send update files. Each one is installed only after you confirm it here.");
    list->addView(action("About YADT", "What it is and whom it owes thanks to.", [] {
        auto* page = new Page();
        page->setTitle("About YADT");
        page->setFooterText("v" APP_VERSION);
        page->setContentView(aboutText());
        page->registerAction("Back", brls::Key::B, [] {
            brls::Application::popView();
            return true;
        });
        brls::Application::pushView(page);
        page->rebuildHints();
    }));
    return list;
}

} // namespace

MainFrame::MainFrame()
{
    setIcon("romfs:/gui_icon.png");
    setTitle("YADT");
    setFooterText("v" APP_VERSION);
    std::vector<console::Title> titles;
    try {
        titles = console::listTitles(Job());
    } catch (const Error& error) {
        brls::Logger::error("{}", error.what());
    }
    // More than seven do not fit below each other.
    addTab("Games", gamesTab(titles));
    addTab("Firmware, NAND", systemTab());
    addTab("Downloads, updates", filesTab());
    addTab("Extras", extrasTab());
    addTab("YOLO Dump", yoloTab(titles));
    addTab("Connections", connectionsTab(titles));
    addTab("Settings", settingsTab());
    registerAction("", brls::Key::B, [] { return true; });
    registerAction("Reload", brls::Key::Y, [] {
        brls::Application::pushView(new MainFrame());
        return true;
    });
}

} // namespace yadt::ui
