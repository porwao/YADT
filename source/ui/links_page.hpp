// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace yadt::ui {

/// Where downloads go on the SD card.
std::string downloadFolder();
/// The page to download links, keep them for later, and change them.
void openLinks();

} // namespace yadt::ui
