// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "games.hpp"

#include <switch.h>

namespace yadt::console {

/// The encrypted files (NCA) of all titles in a storage, as they are stored. Reading one from start
/// to end checks it against its ID, which is made from its content.
Nodes encryptedFiles(NcmStorageId place, const Job& job);

/// One such file. `check`: compare it with its ID, too.
NodePtr encryptedFile(NcmStorageId place, const NcmContentId& id, u64 size, bool check = true);

struct StoredTitle {
    NcmContentMetaKey key;
    u64 size; ///< Of its files together.
};
/// All titles in a storage. Nothing but the console's list is read.
std::vector<StoredTitle> storedTitles(NcmStorageId place, const Job& job);

} // namespace yadt::console
