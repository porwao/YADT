// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/common.hpp"

#include <switch.h>

namespace yadt::console {

/// Has the system load the licence that this console has for an installed game, update or add-on, as
/// it does when the game starts. Without it, only the running game's files can be opened. Returns
/// false when there is nothing to load or the console has no licence.
bool loadLicence(const NcmRightsId& rights, u64 application);

} // namespace yadt::console
