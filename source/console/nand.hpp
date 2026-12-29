// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/nandnet.hpp"

namespace yadt::console {

/// Looks which partitions of the internal storage can be read. Nothing here can write to them.
std::vector<Partition> findPartitions(const Job& job);
/// The three partitions that hold all others.
bool isWholeStorage(u32 id);
/// Whether it has data that belongs to this one console and should never be shared.
bool isUnique(u32 id);

/// A partition that the system decrypts and gives out as files.
struct FilePartition {
    u32 id = 0;
    std::string name;
    NodePtr files; ///< Null: `problem` says why.
    u32 result = 0;
    std::string problem;
};
/// Those that this console has.
std::vector<FilePartition> findFilePartitions();
/// All that can be read, each in a folder, or the one with this number. What cannot be read is in the
/// job's problems.
NodePtr nandFiles(Job& job, int only = -1);

} // namespace yadt::console
