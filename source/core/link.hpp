// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

namespace yadt {

/// An address on the web, taken apart.
struct Link {
    bool secure = true; ///< https, or else http.
    std::string host;   ///< In lower case.
    u16 port = 443;
    std::string target = "/"; ///< Path and query, the way they are sent.
    std::string text() const;
};

/// Takes what somebody typed. Without "https://" in front it is that, or "http://" for a bare address such as
/// 192.168.1.5. Throws an Error that says what is wrong.
Link readLink(const std::string& text);
/// Where `to`, which may be only the end of a link, leads from there.
Link follow(const Link& from, const std::string& to);

/// The name of the file that a link ends in; empty if it ends in a folder.
std::string nameInLink(const Link& link);
/// The name in a "Content-Disposition"; empty if it has none.
std::string nameInHeader(const std::string& disposition);
/// Makes that a name that the SD card and kaiHEN can take. Never empty.
std::string nameForCard(const std::string& name);
/// "game.zip", or the first of "game (2).zip", "game (3).zip", ... that is not in the folder yet.
std::string freeName(const std::string& folder, const std::string& name);

/// "%20" to a space, and so on.
std::string percentDecode(const std::string& text);
/// The opposite, for one part of a path.
std::string percentEncode(const std::string& text);
/// Only changes A to Z.
std::string lowerCase(std::string text);

} // namespace yadt
