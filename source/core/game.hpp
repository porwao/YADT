// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "nup.hpp"

namespace yadt {

/// One of the programs of a game. Most have one; Switch 2 Editions have the Switch 1 game and a
/// Switch 2 version, and collections have one for each game in them.
struct Program {
    u64 id = 0;
    std::string folder = "game"; ///< Where it goes: "game", "game_switch1", "game_switch2", "game_program2".
    std::string label;           ///< For the screen: "Switch 2 version".
    std::string source;          ///< "base game v0", or "base game with update v65536".
    NodePtr exefs;               ///< Folder; null when it cannot be read.
    NodePtr romfs;               ///< The raw image; null when there is none or it cannot be read.
    NodePtr romfsFiles;          ///< Its files, where the console gives only those and no image.
    Nodes control;               ///< control.nacp and icon_*.dat.
    Nodes extras;                ///< Other parts: "logo", "manual", "legal".
    std::vector<std::string> problems; ///< Why parts are missing.
};

struct AddOn {
    u64 id = 0;
    u32 version = 0;
    std::string name;
    std::string source;
    NodePtr romfs;
    std::vector<std::string> problems;
};

/// The content of a game that was chosen to be dumped.
struct GameContent {
    u64 id = 0;
    u32 version = 0;          ///< Of the data in `programs`.
    std::string name;
    std::string displayVersion;
    std::vector<Program> programs;
    std::vector<AddOn> addOns;
    Nodes more;               ///< Further folders next to the programs, such as "update_only".
    std::vector<std::string> notes;
};

/// "Pokemon Legends Z-A [0100F43008C44000][v65536]". Only ASCII: see safeName.
std::string dumpName(const std::string& name, u64 id, u32 version);

struct FolderOptions {
    bool romfsImage = false; ///< RomFS as the one file romfs.bin instead of its files.
};

/// The game as folders: exefs, romfs, control.nacp and icons, and add-ons in "dlc".
NodePtr folderOf(const GameContent& game, const FolderOptions& options);
/// What goes into a NUP. The format takes one program per file, `program`.
std::vector<NupPackage> packagesOf(const GameContent& game, std::size_t program);
/// Problems of all parts, for the screen.
std::vector<std::string> problemsOf(const GameContent& game);

/// The build ID of a program's main module, which cheats and patches are named after; empty if unreadable.
std::string buildId(const NodePtr& exefs);

} // namespace yadt
