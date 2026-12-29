// SPDX-License-Identifier: GPL-3.0-or-later
#include "http.hpp"

#include "archive.hpp"
#include "log.hpp"

#include <algorithm>
#include <cstdio>

namespace yadt {

namespace {

/// An error with an HTTP status of its own.
struct Status : Error {
    int status;
    Status(int status, const std::string& text) : Error(text), status(status) {}
};

std::string decode(const std::string& text)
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

std::string encode(const std::string& text)
{
    std::string out;
    for (const char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c)) || std::strchr("-._~()", c))
            out += c;
        else {
            char code[4];
            std::snprintf(code, sizeof(code), "%%%02X", static_cast<u8>(c));
            out += code;
        }
    }
    return out;
}

std::string escapeHtml(const std::string& text)
{
    std::string out;
    for (const char c : text)
        out += c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '&' ? "&amp;" : c == '"' ? "&quot;" : std::string(1, c);
    return out;
}

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

HttpRequest parse(const std::string& head)
{
    HttpRequest request;
    const std::size_t line = head.find("\r\n");
    const std::size_t one = head.find(' '), two = one == std::string::npos ? one : head.find(' ', one + 1);
    if (two == std::string::npos || two > line)
        throw Status(400, "Bad request");
    request.method = head.substr(0, one);
    std::string target = head.substr(one + 1, two - one - 1);
    const std::size_t mark = target.find('?');
    if (mark != std::string::npos) {
        for (std::size_t at = mark + 1; at < target.size();) {
            const std::size_t end = std::min(target.find('&', at), target.size());
            const std::string part = target.substr(at, end - at);
            const std::size_t equal = part.find('=');
            request.query[decode(part.substr(0, equal))] = equal == std::string::npos ? "" : decode(part.substr(equal + 1));
            at = end + 1;
        }
        target.resize(mark);
    }
    request.path = decode(target);
    if (request.path.empty() || request.path[0] != '/')
        throw Status(400, "Bad request");
    for (std::size_t at = line + 2; at < head.size();) {
        const std::size_t end = std::min(head.find("\r\n", at), head.size()), colon = head.find(':', at);
        if (colon < end) {
            std::size_t start = colon + 1;
            while (start < end && head[start] == ' ')
                start++;
            request.headers[lower(head.substr(at, colon - at))] = head.substr(start, end - start);
        }
        at = end + 2;
    }
    if (request.headers.count("content-length"))
        request.length = std::strtoull(request.headers["content-length"].c_str(), nullptr, 10);
    return request;
}

const char* statusText(int status)
{
    switch (status) {
        case 200: return "OK";
        case 206: return "Partial Content";
        case 302: return "Found";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 416: return "Range Not Satisfiable";
    }
    return "Error";
}

void sendHead(Socket& socket, int status, const std::string& type, u64 length, const std::string& more = "")
{
    socket.send("HTTP/1.1 " + std::to_string(status) + " " + statusText(status) + "\r\nContent-Type: " + type + "\r\nContent-Length: "
        + std::to_string(length) + "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n" + more + "\r\n");
}

void sendText(Socket& socket, const HttpRequest& request, int status, const std::string& type, const std::string& text, const std::string& more = "")
{
    sendHead(socket, status, type, text.size(), more);
    if (request.method != "HEAD")
        socket.send(text);
}

const char* const Style = R"(<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>YADT</title><style>
:root{color-scheme:light dark;--back:#ebebeb;--text:#2d2d2d;--dim:#6b6b6b;--line:#cdcdcd;--accent:#3250f0}
@media(prefers-color-scheme:dark){:root{--back:#2d2d2d;--text:#fff;--dim:#a3a3a3;--line:#4d4d4d;--accent:#00ffc8}}
body{font:16px/1.5 system-ui,sans-serif;background:var(--back);color:var(--text);margin:0 auto;max-width:60rem;padding:1.5rem}
h1{font-size:1.35rem;font-weight:500;border-bottom:1px solid var(--text);padding-bottom:.8rem;overflow-wrap:anywhere}
a{color:var(--accent);text-decoration:none}a:hover,a:focus{text-decoration:underline}
table{border-collapse:collapse;width:100%}td{border-bottom:1px solid var(--line);padding:.6rem .4rem;overflow-wrap:anywhere}
td+td{color:var(--dim);text-align:right;white-space:nowrap}p{color:var(--dim)}input{font:inherit}
</style>)";

std::string page(const NodePtr& folder, const std::string& base, const std::string& path, const Nodes& children, bool uploads)
{
    std::string html = Style;
    const std::string name = path == "/" ? "YADT - Yet Another Dumper Tool" : folder->name();
    html += "<h1>" + escapeHtml(name) + "</h1><table>";
    if (path != "/")
        html += "<tr><td><a href=\"../\">Back</a><td>";
    for (const auto& child : children) {
        const std::string link = encode(child->name());
        html += "<tr><td><a href=\"" + link + (child->isFolder() ? "/" : "") + "\">" + escapeHtml(child->name()) + "</a><td>";
        html += child->isFolder() ? "<a href=\"" + link + "/?tar\">Download as TAR</a>" : sizeText(child->size());
    }
    html += "</table>";
    if (children.empty())
        html += "<p>This folder is empty.</p>";
    if (uploads && path == "/")
        html += R"(<h1>Send an update to the console</h1><p>An update file (.nsp) for a game that is on the console. It is stored on the SD card;
installing it is confirmed on the console.</p><input type="file" id="file" accept=".nsp"> <span id="state"></span><script>
file.onchange=()=>{const f=file.files[0];if(!f)return;const x=new XMLHttpRequest();x.open("PUT",")" + base + R"(/api/upload?name="+encodeURIComponent(f.name));
x.setRequestHeader("X-YADT","1");x.upload.onprogress=e=>state.textContent=(e.loaded/e.total*100).toFixed(1)+" %";
x.onload=()=>state.textContent=x.status==200?"Received. Continue on the console.":x.responseText;x.onerror=()=>state.textContent="The connection broke off.";x.send(f)}</script>)";
    return html;
}

} // namespace

std::string jsonText(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += std::string("\\") + c;
        else if (static_cast<u8>(c) < 0x20) {
            char code[8];
            std::snprintf(code, sizeof(code), "\\u%04x", c);
            out += code;
        } else
            out += c;
    }
    return out + "\"";
}

void HttpServer::start(u16 port, NodePtr root, const std::string& code, Api api, bool uploads)
{
    root_ = std::move(root);
    code_ = code;
    api_ = std::move(api);
    uploads_ = uploads;
    server_.start(port, 8, [this](Socket& socket) { serve(socket); });
}

void HttpServer::serve(Socket& socket)
{
    std::string buffer;
    for (bool keep = true; keep;) {
        std::size_t end;
        while ((end = buffer.find("\r\n\r\n")) == std::string::npos) {
            // One byte at a time would do, too, but bodies must stay in the socket.
            char c;
            if (!socket.receiveSome(&c, 1))
                return;
            buffer += c;
            if (buffer.size() > 0x4000)
                return;
        }
        HttpRequest request;
        try {
            request = parse(buffer.substr(0, end + 2));
            buffer.clear();
            answer(socket, request, keep);
        } catch (const Status& error) {
            sendText(socket, request, error.status, "text/plain; charset=utf-8", std::string(error.what()) + "\n", "Connection: close\r\n");
            keep = false;
        }
    }
}

void HttpServer::answer(Socket& socket, HttpRequest& request, bool& keep)
{
    keep = request.headers["connection"] != "close" && !request.length;
    if (request.method != "GET" && request.method != "HEAD" && request.method != "PUT")
        throw Status(400, "Not supported");
    // Other web sites must not reach the console through the user's browser by a name of theirs.
    const std::string host = request.headers["host"];
    if (host.find_first_not_of("0123456789.:") != std::string::npos && host.compare(0, 9, "localhost"))
        throw Status(403, "Use the address on the console's screen");
    std::string base;
    if (!code_.empty()) {
        base = "/" + code_;
        if (request.path == "/" && request.query.count("code"))
            return sendText(socket, request, 302, "text/plain", "", "Location: /" + encode(request.query["code"]) + "/\r\n");
        if (request.path != base && request.path.compare(0, base.size() + 1, base + "/")) {
            if (request.path != "/")
                std::this_thread::sleep_for(std::chrono::seconds(1)); // Guessing takes too long.
            return sendText(socket, request, request.path == "/" ? 200 : 403, "text/html; charset=utf-8", std::string(Style)
                + "<h1>YADT - Yet Another Dumper Tool</h1><form>Code on the console's screen: <input name=\"code\" inputmode=\"numeric\" autofocus> "
                  "<input type=\"submit\" value=\"Open\"></form>");
        }
        request.path.erase(0, base.size());
        if (request.path.empty())
            return sendText(socket, request, 302, "text/plain", "", "Location: " + base + "/\r\n");
    }

    if (!request.path.compare(0, 5, "/api/")) {
        if (!api_)
            throw Status(404, "Not available now");
        // Browsers let other sites send no request with a header of its own.
        if (request.method == "PUT" && !request.headers.count("x-yadt"))
            throw Status(403, "Not allowed");
        std::string text;
        try {
            text = api_(request, socket);
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) {
            logLine("HTTP " + request.path + ": " + error.what());
            throw Status(400, error.what());
        }
        return sendText(socket, request, 200, "application/json", text);
    }
    if (request.method == "PUT")
        throw Status(403, "This is read-only");

    NodePtr node;
    Nodes children;
    NodePtr tar;
    try {
        node = find(root_, request.path);
        if (node && node->isFolder()) {
            if (request.query.count("tar"))
                tar = tarOf(node->name() + ".tar", node, node->name(), socket.stopFlag());
            else
                children = node->children();
        }
    } catch (const Cancelled&) {
        throw;
    } catch (const Error& error) {
        logLine("HTTP " + request.path + ": " + error.what());
        throw Status(500, error.what());
    }
    if (!node)
        throw Status(404, "No such file");
    if (tar)
        return answerFile(socket, request, tar, "application/x-tar");
    if (!node->isFolder())
        return answerFile(socket, request, node, "application/octet-stream");
    if (request.query.count("json")) {
        std::string json = "{\"name\":" + jsonText(node->name()) + ",\"children\":[";
        for (std::size_t i = 0; i < children.size(); i++)
            json += std::string(i ? "," : "") + "{\"name\":" + jsonText(children[i]->name()) + ",\"folder\":" + (children[i]->isFolder() ? "true" : "false")
                + ",\"size\":" + std::to_string(children[i]->size()) + "}";
        return sendText(socket, request, 200, "application/json", json + "]}");
    }
    if (request.path.back() != '/')
        return sendText(socket, request, 302, "text/plain", "", "Location: " + encode(node->name()) + "/\r\n");
    sendText(socket, request, 200, "text/html; charset=utf-8", page(node, base, request.path, children, uploads_));
}

void HttpServer::answerFile(Socket& socket, const HttpRequest& request, const NodePtr& file, const std::string& type)
{
    u64 start = 0, end = file->size();
    int status = 200;
    std::string more = "Accept-Ranges: bytes\r\nContent-Disposition: attachment; filename*=UTF-8''" + encode(file->name()) + "\r\n";
    const auto range = request.headers.find("range");
    if (range != request.headers.end() && !range->second.compare(0, 6, "bytes=") && range->second.find(',') == std::string::npos) {
        const std::string text = range->second.substr(6);
        const std::size_t dash = text.find('-');
        if (dash == 0) { // The last bytes.
            const u64 count = std::strtoull(text.c_str() + 1, nullptr, 10);
            start = count < end ? end - count : 0;
        } else if (dash != std::string::npos) {
            start = std::strtoull(text.c_str(), nullptr, 10);
            if (dash + 1 < text.size())
                end = std::min<u64>(end, std::strtoull(text.c_str() + dash + 1, nullptr, 10) + 1);
        }
        if (start >= end) {
            sendHead(socket, 416, type, 0, "Content-Range: bytes */" + std::to_string(file->size()) + "\r\n");
            return;
        }
        status = 206;
        more += "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(end - 1) + "/" + std::to_string(file->size()) + "\r\n";
    }
    sendHead(socket, status, type, end - start, more);
    if (request.method != "HEAD")
        sendFile(socket, file, start, end - start, traffic); // On an error the connection ends early.
}

} // namespace yadt
