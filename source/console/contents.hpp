// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "games.hpp"

#include <set>
#include <switch.h>

namespace yadt::console {

/// The encrypted files (NCA) of a title, as they are stored. Reading one from start to end checks
/// it against its ID, which is made from its content. `known`: leaves out what is in it, and adds to it.
Nodes encryptedFiles(NcmStorageId place, const NcmContentMetaKey& key, std::set<std::string>* known = nullptr);
/// All titles in a storage.
std::vector<NcmContentMetaKey> titlesIn(NcmStorageId place);

} // namespace yadt::console
