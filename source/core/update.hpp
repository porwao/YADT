// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "net.hpp"

#include <array>

namespace yadt {

// Consoles share game updates with each other: one system sends the encrypted files of an update,
// the other one installs them. YADT plays the other console: to save an update of this console,
// and to install a saved one.

using ContentId = std::array<u8, 16>;

struct UpdateContent {
    ContentId id {};
    u64 size = 0;
    u8 type = 0; ///< 1 program, 2 data, 3 control, 4 manual, 5 legal, 6 delta.
    bool operator==(const UpdateContent& other) const { return id == other.id; }
};

/// An installed update, as the console's list of contents describes it.
struct UpdateInfo {
    u64 application = 0;
    u64 id = 0;              ///< application | 0x800
    u32 version = 0;
    std::string name;
    bool switch2 = false;    ///< In the format of Switch 2, whose list of files only the console can read.
    u32 requiredSystem = 0;  ///< The oldest firmware that the update runs on; 0: unknown.
    UpdateContent meta;
    std::vector<UpdateContent> contents;
    std::vector<ContentId> rights; ///< Of its tickets.
};

/// "Game [0100...800][v65536].nsp"
std::string updateFileName(const UpdateInfo& update);
/// The 16 bytes that name an update between consoles.
std::array<u8, 16> updateKey(u64 id, u32 version);
/// The list of files as the usual tools write it (.cnmt.xml). `hashes`: of all files, `meta` last.
std::string updateXml(const UpdateInfo& update, const std::vector<std::array<u8, 32>>& hashes);

/// A connection to the system that sends an update. The console's part of the sharing ends with it.
class UpdateLink {
public:
    virtual ~UpdateLink() = default;
    virtual Socket& socket() = 0;
};
using ConnectUpdate = std::function<std::unique_ptr<UpdateLink>()>;

/// The update as an NSP, received from the console's system while it is read.
///
/// Best read from start to end: going back starts the current file again. Each file is checked
/// against its content ID. A broken connection is made again.
NodePtr sharedUpdate(const UpdateInfo& update, ConnectUpdate connect);

/// A saved update that can be installed.
class UpdatePackage {
public:
    /// Throws an Error for anything but a complete game update.
    explicit UpdatePackage(const NodePtr& nsp);
    const UpdateInfo& info() const { return info_; }
    u64 size() const { return size_; }
    /// Compares every file with its content ID.
    void verify(Job& job) const;
    /// Answers the console's system, which asks for the files it needs. Returns when it is done.
    void serve(Socket& socket, Traffic& traffic) const;
    /// Whether the console asked for everything and ended the session itself.
    bool finished() const { return finished_; }

private:
    NodePtr file(const ContentId& id) const;
    UpdateInfo info_;
    u64 size_ = 0;
    std::array<u8, 32> metaHash_ {};
    std::vector<std::pair<ContentId, NodePtr>> files_;
    std::vector<std::pair<ContentId, Bytes>> tickets_; ///< With certificates, as they are sent.
    mutable std::atomic<bool> finished_ { false };
};

} // namespace yadt
