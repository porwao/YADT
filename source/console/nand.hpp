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
/// The calibration data as files, where the raw partition is locked.
NodePtr calibrationFiles();

} // namespace yadt::console
