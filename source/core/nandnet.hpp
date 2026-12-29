// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "net.hpp"

namespace yadt {

/// A partition of the console's internal storage.
struct Partition {
    u32 id = 0;
    std::string name;
    u64 size = 0;
    u32 result = 0;  ///< Why it cannot be read; 0 if it can.
    NodePtr image;   ///< Null when it cannot be read.
};

/// Hands out raw partitions the way cheeky-nands does, so its net_pull.py works with YADT, too,
/// with resuming and checking. It only reads.
class NandServer {
public:
    static constexpr u16 Port = 28900;
    void start(u16 port, std::vector<Partition> partitions);
    void stop() { server_.stop(); }
    bool running() const { return server_.running(); }
    u16 port() const { return server_.port(); }
    Traffic traffic;
private:
    Server server_;
};

} // namespace yadt
