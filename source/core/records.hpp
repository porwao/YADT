// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

#include <map>
#include <utility>

namespace yadt {

/// "2026-12-29 05:04:37", in UTC. Empty for 0.
std::string dateText(u64 posix);

/// The names in a MessagePack map, each with its value as JSON. The console's error reports are
/// such maps. Throws an Error when `data` is something else or is damaged.
using Fields = std::vector<std::pair<std::string, std::string>>;
Fields fieldsOf(const Bytes& data);
/// The fields as a JSON object, one on each line.
std::string jsonOf(const Fields& fields);
/// The value of a text field without its quotes, or a number; empty when there is none.
std::string valueOf(const Fields& fields, const std::string& name);

constexpr std::size_t PlayEventSize = 0x38;
/// The console's record of what ran when, as a table. `events` holds the system's own entries of
/// `PlayEventSize` bytes, the first of which has the number `first`. `titles` are the names by title
/// ID, `users` by ID in hex digits.
std::string playHistoryTable(const Bytes& events, u64 first, const std::map<u64, std::string>& titles, const std::map<std::string, std::string>& users);

/// One field of a CSV table.
std::string csvText(const std::string& text);

} // namespace yadt
