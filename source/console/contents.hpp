// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "games.hpp"

#include <switch.h>

namespace yadt::console {

/// The encrypted files (NCA) of all titles in a storage, as they are stored. Reading one from start
/// to end checks it against its ID, which is made from its content.
Nodes encryptedFiles(NcmStorageId place, const Job& job);

} // namespace yadt::console
