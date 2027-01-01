// SPDX-License-Identifier: GPL-3.0-or-later
//
// Finds the files that make up a game on this console, and opens each one decrypted.
#pragma once

#include "../core/node.hpp"
#include "connection.hpp"

#include <functional>
#include <vector>

namespace yadt::console {

/// The RomFS of a program. libounce has no name for this type.
constexpr auto ProgramData = static_cast<FsFileSystemType>(1);

constexpr u32 NoLicence = 0x7d802;
/// A content does not have the part that was asked for.
constexpr u32 NoSuchPart = 0x7d202;

/// One encrypted file (NCA) of a game.
struct Content {
    NcmContentInfo info = {};
    NcmStorageId place = NcmStorageId_None;
    char path[FS_MAX_PATH] = {};
    u64 program = 0;
    NcmRightsId rights = {}; ///< Which licence it needs; zero for none.
    u8 attributes() const { return info.attr & FsContentAttributes_All; }
    u64 size() const;
};

/// A game, an update or an add-on, with its files.
struct Meta {
    NcmContentMetaKey key = {};
    NcmStorageId place = NcmStorageId_None;
    std::vector<Content> contents;
    explicit operator bool() const { return place != NcmStorageId_None; }
    const Content* find(u8 type, u8 offset) const;
    const Content* program(u64 id) const;
};

const NcmStorageId GamePlaces[] = { NcmStorageId_GameCard, NcmStorageId_SdCard, NcmStorageId_BuiltInUser };

/// The newest version of a game, update or add-on that is on this console.
Meta findMeta(u64 id);
/// The same for a part of the firmware.
Meta findSystemMeta(u64 id);

/// Whether kaiHEN started YADT in the place of this game, or of a part of it. The system gives the
/// data of game and update as one only to the running game.
bool runsAs(u64 application);
/// Whether the system gives out the data of an update's program as one with the game's.
bool joins(const Content& update);
/// What the user can do when it does not.
std::string joinAdvice(u64 program);

/// What the system needs to know to find a game's program files.
struct Owner {
    u64 application = 0;
    /// Where the game itself is. The files of its update are looked for there, too, wherever the
    /// update is: with the update's own storage the system answers 2008-0002.
    NcmStorageId place = NcmStorageId_None;
};
/// The program files of exactly this content. Without that care, the system would give out those of
/// the installed update instead of the game's, and no error. `codeInfo` gets their signature.
NodePtr openExefs(const Content& content, const Owner& owner, Bytes* codeInfo = nullptr);

/// The raw data (RomFS) of a content.
OpenedData openStorage(const Content& content, FsFileSystemType type);
/// The files of a content.
NodePtr openFiles(const std::string& name, const Content& content, FsFileSystemType type);
/// The data of game and update as one, where `joins` says so.
OpenedData openJoined(u64 program);
/// The same for an add-on and its update.
OpenedData openJoinedAddOn(u64 addOn);
/// Has the system load what the running game needs for one of its add-ons.
void prepareAddOn(u64 addOn);
/// The manual of a program with that of its update. The system gives only its files.
NodePtr openJoinedManual(u64 program);

/// Has the system load the licences of a title. Returns whether it loaded any.
bool loadLicences(const Meta& meta, u64 application);
/// Runs `run`, and again if it lacked a licence and `licences` loaded some.
void withLicences(const std::function<bool()>& licences, const std::function<void()>& run);

} // namespace yadt::console
