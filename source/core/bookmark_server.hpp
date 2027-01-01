// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "bookmarks.hpp"
#include "http.hpp"

namespace yadt {

/// A page for the browser of a phone or PC to add bookmarks and edit them, as typing a link on the console takes long.
class BookmarkServer {
public:
    ~BookmarkServer() { stop(); }
    /// `code` empty: anybody in the network may. `bookmarks` has to stay until stop(). Throws an Error.
    void start(Bookmarks& bookmarks, const std::string& code, u16 port);
    void stop() { http_.stop(); }
    u16 port() const { return http_.port(); }
private:
    HttpServer http_;
};

} // namespace yadt
