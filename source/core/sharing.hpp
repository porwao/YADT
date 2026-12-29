// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ftp.hpp"
#include "http.hpp"
#include "mtp.hpp"
#include "nandnet.hpp"
#include "update.hpp"

namespace yadt {

/// Hands out one tree in all the ways YADT knows, and takes updates from the PC.
class Sharing {
public:
    static constexpr u16 HttpPort = 8080, FtpPort = 5021; ///< 5000 belongs to the FTP plugin of kaiHEN.

    struct Options {
        NodePtr root;
        bool usb = false, http = true, ftp = true;
        std::vector<Partition> partitions; ///< Not empty: with the reader of cheeky-nands.
        std::string code;                  ///< Needed to connect over the network; empty: none.
        std::string inbox;                 ///< Where updates from the PC go; empty: take none.
        u64 ftpPort = FtpPort, httpPort = HttpPort, nandPort = NandServer::Port;
        /// Starts sharing an installed update with the computer at `peer`, and describes it.
        std::function<UpdateInfo(u64 application, u32 peer)> shareUpdate;
        /// Bytes free on the SD card.
        std::function<u64()> freeSpace;
        /// The parts of a YOLO dump for yadt.py (see yoloJson); empty: this is none.
        std::string yolo;
    };

    ~Sharing() { stop(); }
    /// Starts what it can. Throws an Error if nothing works.
    void start(Options options);
    void stop();
    bool running() const { return running_; }

    /// What did not start, and why.
    const std::vector<std::string>& problems() const { return problems_; }
    bool usb() const { return mtp_.running(); }
    bool usbConnected() const { return mtp_.connected(); }
    bool http() const { return http_.running(); }
    bool ftp() const { return ftp_.running(); }
    bool nand() const { return nand_.running(); }
    u16 httpPort() const { return http_.port(); }
    u16 ftpPort() const { return ftp_.port(); }
    u16 nandPort() const { return nand_.port(); }
    u64 bytes() const;
    u64 files() const;
    /// The file that was asked for last.
    std::string current() const;
    /// Whether yadt.py has come to the end of the YOLO dump.
    bool yoloDone() const { return yoloDone_; }
    /// The path of an update that arrived since the last call; empty: none.
    std::string received();

private:
    std::string api(const HttpRequest& request, Socket& socket);
    void add(const std::string& path);
    Options options_;
    MtpServer mtp_;
    HttpServer http_;
    FtpServer ftp_;
    NandServer nand_;
    std::vector<std::string> problems_;
    bool running_ = false;
    std::atomic<bool> yoloDone_ { false };
    mutable std::mutex mutex_;
    std::vector<std::string> received_;
    mutable u64 seen_[4] = {};
    mutable int latest_ = 0;
};

/// A code for the network, new each time YADT starts.
std::string newCode();

} // namespace yadt
