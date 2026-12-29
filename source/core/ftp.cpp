// SPDX-License-Identifier: GPL-3.0-or-later
#include "ftp.hpp"

#include "log.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

namespace yadt {

namespace {

/// "/a/b" for `path` as seen from the folder `from`.
std::string resolve(const std::string& from, const std::string& path)
{
    const std::string whole = !path.empty() && path[0] == '/' ? path : from + "/" + path;
    std::vector<std::string> parts;
    for (std::size_t at = 0; at < whole.size();) {
        const std::size_t end = std::min(whole.find('/', at), whole.size());
        const std::string part = whole.substr(at, end - at);
        if (part == "..") {
            if (!parts.empty())
                parts.pop_back();
        } else if (!part.empty() && part != ".")
            parts.push_back(part);
        at = end + 1;
    }
    std::string out;
    for (const auto& part : parts)
        out += "/" + part;
    return out.empty() ? "/" : out;
}

class Session {
public:
    Session(Socket& control, NodePtr root, std::string password, Traffic& traffic)
        : control_(control), root_(std::move(root)), password_(std::move(password)), traffic_(traffic) {}

    void run()
    {
        reply(220, "YADT, read-only");
        std::string line;
        while (readLine(line)) {
            const std::size_t space = line.find(' ');
            std::string command = line.substr(0, space);
            std::transform(command.begin(), command.end(), command.begin(), [](unsigned char c) { return std::toupper(c); });
            const std::string argument = space == std::string::npos ? "" : line.substr(space + 1);
            if (command == "QUIT") {
                reply(221, "Bye");
                return;
            }
            try {
                handle(command, argument);
            } catch (const Cancelled&) {
                throw;
            } catch (const Error& error) {
                logLine("FTP " + command + " " + argument + ": " + error.what());
                closeData();
                reply(550, error.what());
            }
        }
    }

private:
    bool readLine(std::string& line)
    {
        line.clear();
        char c;
        while (control_.receiveSome(&c, 1)) {
            if (c == '\n')
                return true;
            // Telnet codes come before ABOR; they are no text.
            if (c != '\r' && static_cast<u8>(c) < 0xf0 && line.size() < 4096)
                line += c;
        }
        return false;
    }

    void reply(int code, const std::string& text)
    {
        std::string clean = text;
        std::replace(clean.begin(), clean.end(), '\n', ' ');
        control_.send(std::to_string(code) + " " + clean + "\r\n");
    }

    void handle(const std::string& command, const std::string& argument)
    {
        if (command == "USER") {
            allowed_ = password_.empty();
            allowed_ ? reply(230, "Welcome") : reply(331, "The password is the code on the console's screen");
        } else if (command == "PASS") {
            allowed_ = password_.empty() || argument == password_;
            if (!allowed_)
                std::this_thread::sleep_for(std::chrono::seconds(1));
            allowed_ ? reply(230, "Welcome") : reply(530, "The password is the code on the console's screen");
        } else if (command == "FEAT")
            control_.send(std::string("211-Features\r\n UTF8\r\n SIZE\r\n REST STREAM\r\n EPSV\r\n MLST type*;size*;\r\n211 End\r\n"));
        else if (command == "SYST")
            reply(215, "UNIX Type: L8");
        else if (command == "AUTH" || command == "PBSZ" || command == "PROT")
            reply(502, "No encryption");
        else if (!allowed_)
            reply(530, "Log in first");
        else
            handleLoggedIn(command, argument);
    }

    void handleLoggedIn(const std::string& command, const std::string& argument)
    {
        if (command == "NOOP" || command == "ALLO")
            reply(200, "OK");
        else if (command == "OPTS")
            reply(200, "OK");
        else if (command == "PWD" || command == "XPWD")
            reply(257, "\"" + folder_ + "\"");
        else if (command == "CWD" || command == "CDUP" || command == "XCWD") {
            const std::string path = resolve(folder_, command == "CDUP" ? ".." : argument);
            const auto node = find(root_, path);
            // Dolphin tries to enter archives to learn whether they are folders.
            if (!node || !node->isFolder())
                return reply(550, "No such folder");
            folder_ = path;
            reply(250, "OK");
        } else if (command == "TYPE") {
            if (argument.empty() || (argument[0] != 'I' && argument[0] != 'i' && argument[0] != 'L')) {
                binary_ = false; // Fine for listings, which are text.
                reply(200, "Only listings in this mode; files need binary mode");
            } else {
                binary_ = true;
                reply(200, "Binary");
            }
        } else if (command == "MODE" || command == "STRU")
            reply(200, "OK");
        else if (command == "PASV" || command == "EPSV")
            openPassive(command == "EPSV");
        else if (command == "PORT" || command == "EPRT")
            reply(502, "Use passive mode");
        else if (command == "LIST" || command == "NLST" || command == "MLSD")
            list(command, argument);
        else if (command == "MLST") {
            const auto node = get(argument);
            control_.send("250-\r\n " + facts(*node) + " " + resolve(folder_, argument) + "\r\n250 End\r\n");
        } else if (command == "SIZE") {
            const auto node = get(argument);
            if (node->isFolder())
                return reply(550, "This is a folder");
            reply(213, std::to_string(node->size()));
        } else if (command == "MDTM")
            reply(550, "No dates here");
        else if (command == "REST") {
            offset_ = std::strtoull(argument.c_str(), nullptr, 10);
            reply(350, "Starting there");
            return; // Kept for the next command.
        } else if (command == "RETR")
            retrieve(argument);
        else if (command == "ABOR") {
            closeData();
            reply(226, "Stopped");
        } else if (command == "STOR" || command == "DELE" || command == "MKD" || command == "RMD" || command == "RNFR"
            || command == "APPE" || command == "STOU")
            reply(550, "This is read-only");
        else
            reply(502, "Not supported");
        offset_ = 0;
    }

    NodePtr get(const std::string& argument) const
    {
        const auto node = find(root_, resolve(folder_, argument));
        if (!node)
            throw Error("No such file or folder");
        return node;
    }

    static std::string facts(const Node& node)
    {
        return node.isFolder() ? "type=dir;" : "type=file;size=" + std::to_string(node.size()) + ";";
    }

    void openPassive(bool extended)
    {
        closeData();
        Socket listener(::socket(AF_INET, SOCK_STREAM, 0));
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = control_.own();
        socklen_t size = sizeof(address);
        if (!listener || bind(listener.file(), reinterpret_cast<sockaddr*>(&address), size) || listen(listener.file(), 1)
            || getsockname(listener.file(), reinterpret_cast<sockaddr*>(&address), &size))
            throw Error("Cannot open a data connection");
        listener_ = std::move(listener);
        const u16 port = ntohs(address.sin_port);
        if (extended)
            return reply(229, "Entering extended passive mode (|||" + std::to_string(port) + "|)");
        std::string host = addressText(control_.own());
        std::replace(host.begin(), host.end(), '.', ',');
        reply(227, "Entering passive mode (" + host + "," + std::to_string(port >> 8) + "," + std::to_string(port & 0xff) + ")");
    }

    void closeData() { listener_.close(); }

    Socket acceptData()
    {
        if (!listener_)
            throw Error("Use passive mode");
        for (int i = 0; i < 150; i++) {
            if (!listener_.readable(200)) {
                // Leaves when the client is gone or the server stops.
                char c;
                if (control_.readable(0) && ::recv(control_.file(), &c, 1, MSG_PEEK) == 0)
                    throw Error("The connection was closed");
                continue;
            }
            sockaddr_in from = {};
            socklen_t size = sizeof(from);
            Socket data = Socket::adopt(::accept(listener_.file(), reinterpret_cast<sockaddr*>(&from), &size), control_.stopFlag(), 60);
            if (!data || from.sin_addr.s_addr != control_.peer())
                continue; // Somebody else's connection gets no files.
            listener_.close();
            return data;
        }
        throw Error("The data connection did not open");
    }

    void list(const std::string& command, std::string argument)
    {
        // "LIST -a folder": options that some programs add.
        while (!argument.empty() && argument[0] == '-' && command != "MLSD") {
            const std::size_t space = argument.find(' ');
            argument = space == std::string::npos ? "" : argument.substr(space + 1);
        }
        const auto node = get(argument);
        const Nodes nodes = node->isFolder() ? node->children() : Nodes { node };
        std::string text;
        for (const auto& child : nodes) {
            if (command == "NLST")
                text += child->name();
            else if (command == "MLSD")
                text += facts(*child) + " " + child->name();
            else
                text += std::string(child->isFolder() ? "drwxr-xr-x" : "-rw-r--r--") + " 1 yadt yadt " + std::to_string(child->size())
                    + " Jan  1  2026 " + child->name();
            text += "\r\n";
        }
        if (!listener_)
            return reply(425, "Use passive mode");
        reply(150, "Here it comes");
        Socket data = acceptData();
        data.send(text);
        data.close();
        reply(226, "Done");
    }

    void retrieve(const std::string& argument)
    {
        const auto node = get(argument);
        if (node->isFolder())
            return reply(550, "This is a folder");
        // Clients change line endings in text mode, which ruins the files without any error.
        if (!binary_)
            return reply(550, "Switch your FTP program to binary transfers; text mode would damage the file");
        const u64 offset = offset_;
        if (offset > node->size())
            return reply(551, "The file is shorter than that");
        if (!listener_)
            return reply(425, "Use passive mode");
        reply(150, "Here it comes, " + std::to_string(node->size() - offset) + " bytes");
        Socket data = acceptData();
        try {
            sendFile(data, node, offset, node->size() - offset, traffic_);
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) {
            data.close();
            logLine(std::string("FTP: ") + error.what());
            return reply(426, error.what());
        }
        data.close();
        reply(226, "Done");
    }

    Socket& control_;
    NodePtr root_;
    std::string password_;
    Traffic& traffic_;
    Socket listener_;
    std::string folder_ = "/";
    bool allowed_ = false, binary_ = true;
    u64 offset_ = 0;
};

} // namespace

void FtpServer::start(u16 port, NodePtr root, const std::string& password)
{
    // FileZilla alone opens ten or more connections.
    server_.start(port, 10, [this, root, password](Socket& socket) { Session(socket, root, password, traffic).run(); });
}

} // namespace yadt
