// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

namespace yadt {

/// No name server answered.
struct NoAnswer : Error {
    using Error::Error;
};

/// The address, in network order, if `host` is one, such as "192.168.1.5"; else 0.
u32 addressIn(const std::string& host);

/// Asks the name servers for the addresses of a server, one after the other. All are in network order.
///
/// The console's own function for this cannot be stopped and can take a minute without a network. This one can, at
/// any time. Throws an Error, and NoAnswer if there was none within about ten seconds.
std::vector<u32> lookUp(const std::string& host, const std::vector<u32>& servers, const std::atomic<bool>* stop, u16 port = 53);

} // namespace yadt
