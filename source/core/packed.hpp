// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "node.hpp"

namespace yadt {

/// The first bytes of a file; all of it if it is shorter.
Bytes startOf(const NodePtr& file, std::size_t size);

/// Whether a file with this start is packed with Zstandard or Yaz0.
bool isPacked(const Bytes& start);
/// The number of the dictionary that a file with this start was packed with; 0 for none. Some games
/// have a few of them for all of their files.
u32 dictionaryFor(const Bytes& start);
/// What is packed in the file, or as much of its start as asked for. Throws an Error if it is damaged,
/// or larger than `limit` as a whole.
Bytes unpack(const NodePtr& file, u64 limit, u64 onlyStart = ~0ULL, const Bytes& dictionary = {});

/// The files in a SARC, Nintendo's simple archive. Those without a name are called by their number.
/// `file` stays open only as long as one of them is read.
Nodes openSarc(const NodePtr& file);

} // namespace yadt
