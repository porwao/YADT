// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "net.hpp"

#include <map>

namespace yadt {

struct HttpRequest {
    std::string method;
    std::string path;                          ///< Decoded, without the access code: "/Games/...".
    std::map<std::string, std::string> query;
    std::map<std::string, std::string> headers; ///< Names in lower case.
    u64 length = 0;                            ///< Of the body, which is still in the socket.
};

/// Shows a tree in the browser, and to yadt.py on the PC.
///
/// Files support resuming. Any folder can be had as one TAR.
class HttpServer {
public:
    /// Takes requests below "/api/". Returns the answer's text (JSON); throws an Error for a problem.
    using Api = std::function<std::string(const HttpRequest&, Socket&)>;
    /// Makes the first page, in place of the list of files. `base` is what its addresses begin with.
    using Front = std::function<std::string(const std::string& base)>;
    /// `code` empty: anybody may read. Otherwise addresses start with it.
    void start(u16 port, NodePtr root, const std::string& code, Api api = nullptr, bool uploads = false, Front front = nullptr);
    void stop() { server_.stop(); }
    bool running() const { return server_.running(); }
    u16 port() const { return server_.port(); }
    int connections() const { return server_.connections(); }
    Traffic traffic;
private:
    void serve(Socket& socket);
    void answer(Socket& socket, HttpRequest& request, bool& keep);
    void answerFile(Socket& socket, const HttpRequest& request, const NodePtr& file, const std::string& type);
    NodePtr root_;
    std::string code_;
    Api api_;
    Front front_;
    bool uploads_ = false;
    Server server_;
};

/// `text` as a JSON string, with the quotes.
std::string jsonText(const std::string& text);
/// `text` for the inside of a web page.
std::string escapeHtml(const std::string& text);
/// A whole page in YADT's looks. `content` is HTML.
std::string webPage(const std::string& content);

} // namespace yadt
