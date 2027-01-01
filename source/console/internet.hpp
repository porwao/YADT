// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/common.hpp"

namespace yadt::console {

/// The addresses of a server, in network order, from the name servers in the console's network settings. Throws an
/// Error, and NoAnswer if it may work a little later.
std::vector<u32> lookUp(const std::string& host, const std::atomic<bool>* stop);

} // namespace yadt::console
