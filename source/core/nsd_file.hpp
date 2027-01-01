// SPDX-License-Identifier: GPL-3.0-or-later
//
// Writes a game as NSD, the format by Ben216k (https://github.com/Ben216k/NSD), with that project's own
// library. The same game gives the same file, whichever tool writes it.
#pragma once

#include "job.hpp"
#include "node.hpp"

namespace yadt {

/// A part of a content, decrypted: either a RomFS image, or files that go into a PFS0.
struct NsdPart {
    u32 index = 0;
    NodePtr romfs;
    Nodes files;
    Bytes codeInfo = {}; ///< Of program files: the signature that the console gave with them, if any.
};

/// One encrypted file (NCA) of the game.
struct NsdItem {
    std::string id;    ///< 32 hex digits.
    u64 size = 0;
    std::string label; ///< For messages: "update v65536, program".
    NodePtr raw;       ///< As the console stores it.
    std::function<std::vector<NsdPart>()> open;
};

/// The game, an update, an add-on or an add-on's update.
struct NsdTitle {
    std::string label; ///< "base game v0"
    NsdItem meta;
    std::vector<NsdItem> items; ///< All others that the console has of it.
};

struct NsdGame {
    std::string fileName;
    std::vector<NsdTitle> titles;
};

struct NsdOptions {
    int threads = 1;
    bool verify = false; ///< Read everything back and compare it.
};
struct NsdResult {
    std::string path;
    u64 size = 0;
    bool split = false;
    std::vector<std::string> notes;
};

/// Writes the game to `folder` on the SD card. An NSD is always complete: if one thing cannot be
/// read, there is no file, and an Error says why.
NsdResult writeNsd(const NsdGame& game, const std::string& folder, const NsdOptions& options, Job& job);

/// "Name [ID][v1.0.2].nsd". `program` is the lowest ID of a Switch 2 program in the file, else that of the game.
std::string nsdName(const std::string& name, u64 program, const std::string& displayVersion);

/// Whether files that a mod adds are in the data of a running game: kaiHEN puts them after the tables.
bool hasModFiles(const NodePtr& romfs);
/// The image that Nintendo's tools make of these files, for data that the console gives only as files.
Bytes buildRomfs(const NodePtr& folder);

} // namespace yadt
