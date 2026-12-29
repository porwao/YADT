// SPDX-License-Identifier: GPL-3.0-or-later
// Hands out made-up games the way the console does, for the tests in Python.
//
//   serve net <folder>            browser, FTP and NAND reader; prints the ports
//   serve usb <folder> <socket>   USB, over a socket (host_transport.c)
//   serve update <file.nsp>       plays the console that shares the update
//   serve fetch <port> <file.nsp> <folder>  receives that update from 127.0.0.1
#include "sample.hpp"

#include "../source/core/disk.hpp"
#include "../source/core/log.hpp"
#include "../source/core/sharing.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <iostream>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace yadt;

extern "C" int g_tp_fd;

static NodePtr tree()
{
    const auto game = sample::game();
    const auto folder = folderOf(game, {});
    return Node::folder("YADT", Nodes {
        Node::folder("Games", Nodes { Node::folder(dumpName(game.name, game.id, game.version), Nodes {
            folder, Node::renamed(folder, "Same <again> & \"more\"") }) }),
        Node::folder("Large", Nodes { sample::pattern("five.bin", (5ULL << 30) + 12345, 99), sample::pattern("packet.bin", 4096 * 3 - 12, 5),
            sample::pattern("small.bin", 1000, 6), Node::text("empty.bin", ""), sample::broken("broken.bin", 5000000) }),
        Node::folder("Unreadable", [] () -> Nodes { throw Error("Broken on purpose"); }),
    });
}

namespace {
class LocalLink : public UpdateLink {
public:
    explicit LocalLink(u16 port) : socket_(Socket::connect(htonl(INADDR_LOOPBACK), port, nullptr, 10)) {}
    Socket& socket() override { return socket_; }
private:
    Socket socket_;
};
} // namespace

int main(int count, char** arguments)
{
    const std::string mode = count > 2 ? arguments[1] : "";
    try {
        if (mode == "net" || mode == "usb") {
            makeFolders(arguments[2]);
            openLog(std::string(arguments[2]) + "/log.txt");
        }
        if (mode == "net") {
            Server console; // Shares the update that is asked for.
            const std::string nsp = count > 3 ? arguments[3] : "";
            std::unique_ptr<UpdatePackage> package;
            Traffic traffic;
            Sharing::Options options;
            options.root = tree();
            options.httpPort = options.ftpPort = options.nandPort = 0;
            options.code = "123456";
            options.inbox = std::string(arguments[2]) + "/inbox";
            options.partitions = { { 0, "BootPartition1Root", 0x400000, 0, sample::pattern("0", 0x400000, 1) },
                { 20, "UserDataRoot", 5ULL << 30, 0, sample::pattern("20", 5ULL << 30, 2) }, { 28, "CalibrationFile", 0, 0x2ee202, nullptr } };
            if (!nsp.empty()) {
                package = std::make_unique<UpdatePackage>(diskNode(nsp.substr(nsp.rfind('/') + 1), nsp));
                options.shareUpdate = [&](u64, u32) {
                    if (!console.running())
                        console.start(55556, 2, [&](Socket& socket) { package->serve(socket, traffic); });
                    return package->info();
                };
            }
            Sharing sharing;
            sharing.start(options);
            for (const auto& problem : sharing.problems())
                std::cerr << problem << std::endl;
            std::cout << sharing.httpPort() << " " << sharing.ftpPort() << " " << sharing.nandPort() << std::endl;
            std::string line;
            while (std::getline(std::cin, line))
                std::cout << sharing.received() << std::endl;
        } else if (mode == "usb") {
            g_tp_fd = socket(AF_UNIX, SOCK_STREAM, 0);
            sockaddr_un address = {};
            address.sun_family = AF_UNIX;
            std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", arguments[3]);
            if (connect(g_tp_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)))
                return 2;
            MtpServer server;
            server.start(tree(), std::string(arguments[2]) + "/inbox", [](const std::string& path) { std::cout << path << std::endl; });
            std::string line;
            std::getline(std::cin, line);
        } else if (mode == "update") {
            const std::string path = arguments[2];
            const UpdatePackage package(diskNode(path.substr(path.rfind('/') + 1), path));
            Traffic traffic;
            Server server;
            server.start(0, 2, [&](Socket& socket) { package.serve(socket, traffic); });
            std::cout << server.port() << std::endl;
            std::string line;
            std::getline(std::cin, line);
            std::cout << (package.finished() ? "finished" : "unfinished") << std::endl;
        } else if (mode == "fetch" && count > 4) {
            const std::string path = arguments[3];
            const UpdatePackage package(diskNode(path.substr(path.rfind('/') + 1), path));
            Job job;
            const u16 port = std::atoi(arguments[2]);
            const auto result = copyTo(sharedUpdate(package.info(), [port] { return std::make_unique<LocalLink>(port); }), arguments[4], {}, job);
            for (const auto& problem : job.problems())
                std::cerr << problem << std::endl;
            std::cout << result.path << std::endl;
        } else {
            std::cerr << "See the start of serve.cpp" << std::endl;
            return 2;
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
    return 0;
}
