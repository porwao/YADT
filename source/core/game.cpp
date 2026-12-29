// SPDX-License-Identifier: GPL-3.0-or-later
#include "game.hpp"

#include "nacp.hpp"

#ifndef APP_VERSION
#define APP_VERSION "test"
#endif

namespace yadt {

std::string dumpName(const std::string& name, u64 id, u32 version, u32 partsOf)
{
    const std::string safe = safeName(name, true);
    return (safe.empty() ? "" : safe + " ") + "[" + titleId(id) + "][v" + std::to_string(version) + "]" + (partsOf ? " with parts of v" + std::to_string(partsOf) : "");
}

std::string buildId(const NodePtr& exefs)
{
    try {
        const auto main = childOf(exefs, "main");
        if (!main || main->size() < 0x60)
            return "";
        u8 id[0x20];
        main->open()->read(0x40, id, sizeof(id));
        std::string text = hex(id, sizeof(id));
        while (text.size() > 16 && text.compare(text.size() - 2, 2, "00") == 0)
            text.resize(text.size() - 2);
        return text;
    } catch (const Error&) {
        return "";
    }
}

/// Icons are JPEG pictures, whatever their names in the game say.
static NodePtr controlFile(const NodePtr& file)
{
    const std::string& name = file->name();
    if (name.size() > 9 && !name.compare(0, 5, "icon_") && !name.compare(name.size() - 4, 4, ".dat"))
        return Node::renamed(file, name.substr(0, name.size() - 4) + ".jpg");
    return file;
}

static void addRomfs(Nodes& to, const NodePtr& image, const FolderOptions& options)
{
    if (!image)
        return;
    if (options.romfsImage)
        to.push_back(Node::renamed(image, "romfs.bin"));
    else
        to.push_back(Node::folder("romfs", [image] { return openRomfs(image); }));
}

static std::string describe(const GameContent& game)
{
    std::string text = game.name + "\nTitle ID: " + titleId(game.id) + "\nVersion: " + game.displayVersion + " (v"
        + std::to_string(game.version) + ")\nDumped with YADT " APP_VERSION " (Yet Another Dumper Tool)\n";
    for (const auto& program : game.programs) {
        text += "\n" + program.folder + "/\n  " + (program.label.empty() ? "" : program.label + ", ") + "program " + titleId(program.id)
            + "\n  from the " + program.source + "\n";
        const std::string id = buildId(program.exefs);
        if (!id.empty())
            text += "  build ID " + id + "\n";
        for (const auto& problem : program.problems)
            text += "  MISSING: " + problem + "\n";
        for (const auto& note : program.notes)
            text += "  " + note + "\n";
    }
    for (const auto& addOn : game.addOns) {
        text += "\nDLC " + titleId(addOn.id) + " v" + std::to_string(addOn.version) + (addOn.name.empty() ? "" : " " + addOn.name) + "\n";
        if (!addOn.source.empty())
            text += "  from the " + addOn.source + "\n";
        for (const auto& problem : addOn.problems)
            text += "  MISSING: " + problem + "\n";
    }
    for (const auto& note : game.notes)
        text += "\n" + note + "\n";
    return text;
}

NodePtr folderOf(const GameContent& game, const FolderOptions& options)
{
    Nodes top;
    for (const auto& program : game.programs) {
        Nodes parts;
        if (program.exefs)
            parts.push_back(program.exefs->name() == "exefs" ? program.exefs : Node::renamed(program.exefs, "exefs"));
        addRomfs(parts, program.romfs, options);
        for (const auto& file : program.control)
            parts.push_back(controlFile(file));
        for (const auto& extra : program.extras)
            parts.push_back(extra);
        if (!parts.empty())
            top.push_back(Node::folder(program.folder, std::move(parts)));
    }
    Nodes addOns;
    for (const auto& addOn : game.addOns) {
        Nodes parts;
        addRomfs(parts, addOn.romfs, options);
        if (!parts.empty())
            addOns.push_back(Node::folder(dumpName(addOn.name, addOn.id, addOn.version), std::move(parts)));
    }
    if (!addOns.empty())
        top.push_back(Node::folder("dlc", std::move(addOns)));
    top.insert(top.end(), game.more.begin(), game.more.end());
    top.push_back(Node::text("info.txt", describe(game)));
    return Node::folder(dumpName(game.name, game.id, game.version, game.partsOf), std::move(top));
}

std::vector<NupPackage> packagesOf(const GameContent& game, std::size_t index)
{
    std::vector<NupPackage> packages;
    const auto romfsOf = [](const NodePtr& image) {
        return image ? Node::folder("romfs", [image] { return openRomfs(image); }) : nullptr;
    };
    if (index < game.programs.size()) {
        const auto& program = game.programs[index];
        NupPackage package;
        package.id = program.id ? program.id : game.id;
        package.version = program.version ? program.version : game.version;
        package.exefs = program.exefs;
        package.romfs = romfsOf(program.romfs);
        package.name = game.name;
        for (const auto& file : program.control) {
            if (file->name() == "control.nacp")
                package.nacp = file->readAll();
            else if (const std::string language = iconLanguage(file->name()); !language.empty())
                package.icons.emplace_back(language, file->readAll());
        }
        packages.push_back(std::move(package));
    }
    for (const auto& addOn : game.addOns) {
        if (!addOn.romfs)
            continue;
        NupPackage package;
        package.kind = NupPackage::AddOn;
        package.id = addOn.id;
        package.version = addOn.version;
        package.romfs = romfsOf(addOn.romfs);
        package.name = addOn.name;
        packages.push_back(std::move(package));
    }
    return packages;
}

std::vector<std::string> problemsOf(const GameContent& game)
{
    std::vector<std::string> all;
    const auto add = [&all](const std::string& where, const std::vector<std::string>& problems) {
        for (const auto& problem : problems)
            all.push_back(where + problem);
    };
    for (const auto& program : game.programs)
        add(game.programs.size() > 1 ? program.label + ": " : "", program.problems);
    for (const auto& addOn : game.addOns)
        add("DLC " + titleId(addOn.id) + ": ", addOn.problems);
    return all;
}

} // namespace yadt
