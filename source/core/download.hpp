// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "job.hpp"
#include "sha256.hpp"

#include <functional>

namespace yadt {

struct DownloadOptions {
    std::string folder;       ///< On the SD card. Gets created.
    std::string certificates; ///< Who may vouch for servers, as a PEM file.
    /// The addresses of a server, in network order. Throws an Error; NoAnswer if it may work a little later.
    std::function<std::vector<u32>(const std::string& host, const std::atomic<bool>* stop)> lookUp;
    /// Bytes free in the folder; empty: do not check.
    std::function<u64(const std::string&)> freeSpace;
    int patience = 20; ///< Seconds without a byte, after which the connection counts as broken.
    int pause = 1000;  ///< Milliseconds before it tries again. Doubles each time.
};

struct Downloaded {
    std::string path; ///< On the SD card.
    std::string server;
    u64 size = 0;
    Hash hash = {};
    bool split = false;    ///< In pieces, as the card cannot hold files over 4 GiB.
    bool encrypted = true; ///< All the way, also where the link only led to another one.
};

/// Saves the file that a link leads to, under the name that the server gives it, and never over another file.
///
/// When the connection breaks off, it goes on from there, if the server can do that and the file is still the same. On
/// an error and when cancelled, nothing stays behind. A web page is an error, unless the link ends in ".html".
Downloaded download(const std::string& link, const DownloadOptions& options, Job& job);

} // namespace yadt
