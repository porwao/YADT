// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "net.hpp"
#include "node.hpp"

namespace yadt {

/// Shows a tree to a PC over USB (MTP), the way phones show their files.
///
/// Everything is read-only, except that a second drive, "Updates to install", takes update files
/// if a folder for them is given.
class MtpServer {
public:
    ~MtpServer() { stop(); }
    /// `updates`: where files from the PC go; empty: do not take any. `received` is called with the
    /// path of each complete file, in the USB thread. Throws an Error when USB cannot be used.
    void start(NodePtr root, const std::string& updates = "", std::function<void(const std::string&)> received = nullptr);
    void stop();
    bool running() const { return thread_.joinable(); }
    /// Whether a PC is connected.
    bool connected() const { return connected_; }
    Traffic traffic;
private:
    std::thread thread_;
    std::atomic<bool> connected_ { false };
};

} // namespace yadt
