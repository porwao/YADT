// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "net.hpp"

namespace yadt {

/// Lets FTP programs read a tree. Nothing can be written.
class FtpServer {
public:
    /// `password` empty: anybody may log in.
    void start(u16 port, NodePtr root, const std::string& password);
    void stop() { server_.stop(); }
    bool running() const { return server_.running(); }
    u16 port() const { return server_.port(); }
    int connections() const { return server_.connections(); }
    Traffic traffic;
private:
    Server server_;
};

} // namespace yadt
