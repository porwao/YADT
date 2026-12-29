// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/common.hpp"

namespace yadt::console {

/// Where everything goes on the SD card.
extern const char* const Root;

/// Opens the services that YADT needs. One that is not there only takes its own functions away.
void startServices();
void stopServices();
/// The console's address in the local network, such as "192.168.1.20"; empty when offline.
std::string ownAddress();
/// Bytes free where `folder` is.
u64 freeSpace(const std::string& folder);
/// Keeps the console from going to sleep while something runs.
void keepAwake(bool on);

} // namespace yadt::console
