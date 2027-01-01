// SPDX-License-Identifier: GPL-3.0-or-later
#include "link.hpp"

#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

namespace yadt {

std::string lowerCase(std::string text)
{
    for (char& c : text)
        if (c >= 'A' && c <= 'Z')
            c += 32;
    return text;
}

std::string percentDecode(const std::string& text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); i++) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const Bytes byte = unhex(text.substr(i + 1, 2));
            if (!byte.empty()) {
                out += static_cast<char>(byte[0]);
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

static bool plain(u8 c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

static void appendEncoded(std::string& out, u8 c)
{
    char code[4];
    std::snprintf(code, sizeof(code), "%%%02X", c);
    out += code;
}

std::string percentEncode(const std::string& text)
{
    std::string out;
    for (const char c : text) {
        if (plain(c) || (c && std::strchr("-._~()", c)))
            out += c;
        else
            appendEncoded(out, c);
    }
    return out;
}

/// What a request cannot have gets encoded; everything else stays, also a "%" that is there already.
static std::string targetOf(const std::string& text)
{
    std::string out;
    for (const char c : text) {
        const u8 byte = c;
        if (byte <= 0x20 || byte >= 0x7f || std::strchr("\"<>\\^`{|}", c))
            appendEncoded(out, byte);
        else
            out += c;
    }
    return out;
}

/// Takes "." and ".." out of a path.
static std::string tidyPath(const std::string& path)
{
    std::vector<std::string> parts;
    bool folder = false;
    for (std::size_t at = 1; at <= path.size();) {
        const std::size_t end = std::min(path.find('/', at), path.size());
        const std::string part = path.substr(at, end - at);
        folder = part == "." || part == "..";
        if (part == ".." && !parts.empty())
            parts.pop_back();
        if (!folder)
            parts.push_back(part);
        at = end + 1;
    }
    std::string out;
    for (const auto& part : parts)
        out += "/" + part;
    return folder || out.empty() ? out + "/" : out;
}

static bool isNumeric(const std::string& host) { return host.find_first_not_of("0123456789.") == std::string::npos; }

std::string Link::text() const
{
    return (secure ? "https://" : "http://") + host + (port == (secure ? 443 : 80) ? "" : ":" + std::to_string(port)) + target;
}

Link readLink(const std::string& given)
{
    const std::size_t first = given.find_first_not_of(" \t\r\n"), last = given.find_last_not_of(" \t\r\n");
    if (first == std::string::npos)
        throw Error("There is no link");
    std::string text = given.substr(first, last - first + 1);
    text.resize(std::min(text.find('#'), text.size())); // The place in a page. Servers do not get that.

    Link link;
    std::size_t at = text.find("://");
    const bool named = at != std::string::npos && at < text.find_first_of("/?");
    if (named) {
        const std::string kind = lowerCase(text.substr(0, at));
        if (kind != "http" && kind != "https")
            throw Error("YADT can download from links that begin with https:// or http://, but not with " + text.substr(0, at) + "://");
        link.secure = kind == "https";
        at += 3;
    } else
        at = 0;
    const std::size_t end = std::min(text.find_first_of("/?\\", at), text.size());
    std::string host = lowerCase(text.substr(at, end - at));
    if (host.find('@') != std::string::npos)
        throw Error("Links with a user name in them do not work in YADT");
    if (!host.empty() && host[0] == '[')
        throw Error("The console has no IPv6, which this link needs");
    std::string port;
    const std::size_t colon = host.find(':');
    if (colon != std::string::npos) {
        port = host.substr(colon + 1);
        host.resize(colon);
        if (port.empty() && !named) // Such as "magnet:?...".
            throw Error("YADT can only download from links that begin with https:// or http://");
    }
    if (!host.empty() && host.back() == '.')
        host.pop_back();
    if (host.empty())
        throw Error("This link has no server in it");
    for (const char c : host) {
        if (static_cast<u8>(c) >= 0x80)
            throw Error("Write the server's name in the form with \"xn--\" that browsers copy");
        if (!plain(c) && c != '-' && c != '.' && c != '_')
            throw Error("\"" + host + "\" is not the name of a server");
    }
    if (host.size() > 253 || host[0] == '.' || host.find("..") != std::string::npos)
        throw Error("\"" + host + "\" is not the name of a server");
    if (!named)
        link.secure = !isNumeric(host); // At home there are no certificates.
    link.port = link.secure ? 443 : 80;
    if (!port.empty()) {
        const unsigned long number = port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos ? 0 : std::stoul(port);
        if (!number || number > 0xffff)
            throw Error("\"" + port + "\" is not the number of a port");
        link.port = static_cast<u16>(number);
    }
    link.host = host;
    link.target = targetOf(text.substr(end));
    if (link.target.empty() || link.target[0] != '/')
        link.target.insert(0, "/");
    const std::size_t query = std::min(link.target.find('?'), link.target.size());
    link.target = tidyPath(link.target.substr(0, query)) + link.target.substr(query);
    return link;
}

Link follow(const Link& from, const std::string& given)
{
    const std::size_t first = given.find_first_not_of(" \t");
    const std::string to = first == std::string::npos ? "" : given.substr(first);
    const std::size_t colon = to.find(':');
    if (colon != std::string::npos && colon && colon < to.find_first_of("/?#"))
        return readLink(to);
    if (!to.compare(0, 2, "//"))
        return readLink((from.secure ? "https:" : "http:") + to);
    const std::string path = from.target.substr(0, from.target.find('?'));
    const std::string start = Link { from.secure, from.host, from.port, "" }.text();
    if (to.empty() || to[0] == '#')
        return from;
    if (to[0] == '/')
        return readLink(start + to);
    if (to[0] == '?')
        return readLink(start + path + to);
    return readLink(start + path.substr(0, path.rfind('/') + 1) + to);
}

std::string nameInLink(const Link& link)
{
    const std::string path = link.target.substr(0, link.target.find('?'));
    return percentDecode(path.substr(path.rfind('/') + 1));
}

/// Old letters of one byte to UTF-8.
static std::string fromLatin(const std::string& text)
{
    std::string out;
    for (const char c : text) {
        const u8 byte = c;
        if (byte < 0x80)
            out += c;
        else {
            out += static_cast<char>(0xc0 | byte >> 6);
            out += static_cast<char>(0x80 | (byte & 0x3f));
        }
    }
    return out;
}

std::string nameInHeader(const std::string& text)
{
    std::string name, better;
    // "attachment; filename=\"a; b.zip\"; filename*=UTF-8''a%3B%20b.zip"
    for (std::size_t at = text.find(';'); at != std::string::npos && at < text.size();) {
        at = text.find_first_not_of("; \t", at);
        if (at == std::string::npos)
            break;
        const std::size_t end = text.find_first_of("=;", at);
        if (end == std::string::npos)
            break;
        if (text[end] == ';') {
            at = end;
            continue;
        }
        std::string key = lowerCase(text.substr(at, end - at)), value;
        key.resize(key.find_last_not_of(" \t") + 1);
        at = text.find_first_not_of(" \t", end + 1);
        if (at == std::string::npos)
            break;
        if (text[at] == '"') {
            for (at++; at < text.size() && text[at] != '"'; at++) {
                // Some servers put in a path of Windows with single backslashes.
                if (text[at] == '\\' && at + 1 < text.size() && (text[at + 1] == '"' || text[at + 1] == '\\'))
                    at++;
                value += text[at];
            }
            at = text.find(';', at);
        } else {
            const std::size_t stop = std::min(text.find(';', at), text.size());
            value = text.substr(at, stop - at);
            value.resize(value.find_last_not_of(" \t") + 1);
            at = stop;
        }
        if (key == "filename")
            name = value;
        else if (key == "filename*") {
            const std::size_t one = value.find('\''), two = one == std::string::npos ? one : value.find('\'', one + 1);
            if (two != std::string::npos) {
                const std::string decoded = percentDecode(value.substr(two + 1));
                better = lowerCase(value.substr(0, one)) == "iso-8859-1" ? fromLatin(decoded) : decoded;
            }
        }
    }
    if (!better.empty())
        name = better;
    return name.substr(name.find_last_of("/\\") + 1); // Only the name, or a server could choose the folder.
}

/// Where the ending begins: "a.tar.gz" has the one of both parts.
static std::size_t endingAt(const std::string& name)
{
    std::size_t dot = name.rfind('.');
    if (dot == std::string::npos || !dot)
        return name.size();
    if (dot >= 4 && lowerCase(name.substr(dot - 4, 4)) == ".tar" && dot > 4)
        dot -= 4;
    return dot;
}

std::string nameForCard(const std::string& name)
{
    // The ending by itself: a name can be all in Japanese, and a long one must not lose its ending.
    const std::size_t dot = endingAt(name);
    const std::string ending = safeName(name.substr(dot), true);
    std::string start = safeName(name.substr(0, dot), true);
    if (start.find_first_not_of("._- ") == std::string::npos)
        start = "Download";
    if (ending.size() > 20)
        return start;
    if (start.size() + ending.size() > 120)
        start.resize(120 - ending.size());
    return start + ending;
}

std::string freeName(const std::string& folder, const std::string& name)
{
    const auto taken = [&folder](const std::string& one) {
        struct stat info;
        // The second: a file over 4 GiB in pieces.
        return !stat((folder + "/" + one).c_str(), &info) || !stat((folder + "/" + one + ".00").c_str(), &info);
    };
    if (!taken(name))
        return name;
    const std::size_t dot = endingAt(name);
    for (int i = 2;; i++) {
        const std::string other = name.substr(0, dot) + " (" + std::to_string(i) + ")" + name.substr(dot);
        if (!taken(other))
            return other;
    }
}

} // namespace yadt
