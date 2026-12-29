// SPDX-License-Identifier: GPL-3.0-or-later
//
// The YOLO Dump with a made-up console.
//
//   yolo_test <folder>     onto a made-up SD card
//   yolo_test serve        for the PC; prints the port. For yolo_test.py
#include "sample.hpp"

#include "../source/core/sharing.hpp"
#include "../source/core/yolo.hpp"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/stat.h>
#include <thread>

using namespace yadt;

static int failed = 0;
#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            failed++;                                                        \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);       \
        }                                                                    \
    } while (0)

static bool exists(const std::string& path)
{
    struct stat info;
    return !stat(path.c_str(), &info);
}
static std::string textOf(const std::string& path)
{
    std::stringstream text;
    text << std::ifstream(path).rdbuf();
    return text.str();
}

static int opened = 0; ///< How often a part was asked for its files.

static YoloPart part(const std::string& folder, const std::string& name, int stage, u64 size, NodePtr node)
{
    return { folder, name, stage, size, [node](Job&) { opened++; return node; } };
}

static YoloParts sampleParts()
{
    YoloParts parts = {
        part("NAND", "User", 5, 900000000, sample::pattern("User.bin", 900000000, 1)), // Does not fit.
        part("Games", "Big", 1, 3000000, Node::folder("Big", Nodes { sample::pattern("a.bin", 2000000, 2), Node::folder("sub", Nodes { sample::pattern("b.bin", 1000000, 3) }) })),
        part("Games", "Small", 1, 5000, Node::folder("Small", Nodes { sample::pattern("c.bin", 5000, 4), sample::broken("bad.bin", 100) })),
        part("Extras", "Report", 0, 10, Node::text("Report.txt", "report")),
        part("Extras", "Nothing", 0, 20, nullptr),
        part("Extras", "Broken file", 0, 30, sample::broken("whole.bin", 30)),
    };
    parts.push_back({ "Games", "Unreadable", 1, 6000, [](Job& job) -> NodePtr { job.problem("A hint"); throw Error("Refused\non two lines"); } });
    parts.push_back({ "Games", "Out of memory", 1, 7000, [](Job&) -> NodePtr { throw std::bad_alloc(); } });
    sortParts(parts);
    return parts;
}

static void testCard(const std::string& root)
{
    const YoloParts parts = sampleParts();
    std::string order;
    for (const auto& one : parts)
        order += one.name + ",";
    CHECK(order == "Report,Nothing,Broken file,Small,Unreadable,Out of memory,Big,User,");
    CHECK(sizeOf(parts) == 903018060);

    const std::string folder = root + "/YOLO Dump";
    removeAll(folder);
    CHECK(finishedParts(folder).empty());
    CopyOptions options;
    options.freeSpace = [](const std::string&) { return 100000000; };
    {
        YoloDump dump(parts, folder, options, false);
        CHECK(dump.status().total.bytes == sizeOf(parts));
        CHECK(dump.status().done.bytes == 0);
        std::atomic<bool> over { false };
        std::thread thread([&] { dump.run(); over = true; });
        u64 before = 0;
        bool backwards = false, tooMuch = false;
        while (!over) {
            const auto status = dump.status();
            backwards |= status.done.bytes < before;
            tooMuch |= status.done.bytes > status.total.bytes;
            before = status.done.bytes;
        }
        thread.join();
        CHECK(!backwards);
        CHECK(!tooMuch);
        const auto status = dump.status();
        CHECK(status.part == 8 && status.parts == 8);
        CHECK(status.failed == 5); // Nothing, Broken file, Unreadable, Out of memory, User
        CHECK(status.files == 4);
        CHECK(status.bytes == 3005006);
        CHECK(status.done.bytes == status.total.bytes);
        CHECK(dump.problems().size() == 7);
        bool space = false;
        for (const auto& problem : dump.problems())
            space |= problem.find("User: Not enough space") == 0;
        CHECK(space);
    }
    CHECK(exists(folder + "/Games/Big/sub/b.bin"));
    CHECK(exists(folder + "/Games/Small/PROBLEMS.txt"));
    CHECK(textOf(folder + "/Extras/Report.txt") == "report");
    CHECK(!exists(folder + "/NAND/User.bin") && !exists(folder + "/NAND/User.bin.part"));
    CHECK((finishedParts(folder) == std::set<std::string> { "Extras/Report", "Games/Small", "Games/Big" }));
    CHECK(textOf(folder + "/" + YoloDump::Report).find("FAILED\tGames/Unreadable\tRefused on two lines\n") != std::string::npos);

    // Again: only what is missing.
    opened = 0;
    {
        options.verify = true;
        YoloDump dump(parts, folder, options, false);
        dump.run();
        CHECK(opened == 3); // Nothing, Broken file, User
        CHECK(dump.status().skipped == 3);
        CHECK(dump.status().failed == 5);
    }
    // From the start.
    opened = 0;
    {
        std::ofstream(folder + "/old.txt") << "old";
        YoloDump dump(parts, folder, options, true);
        dump.run();
        CHECK(opened == 6);
        CHECK(!exists(folder + "/old.txt"));
        CHECK(finishedParts(folder).size() == 3);
        CHECK(dump.status().done.bytes == dump.status().total.bytes);
    }
    // The app ends in the middle.
    {
        options.freeSpace = nullptr;
        YoloParts endless = { part("Games", "First", 0, 10, Node::text("First.txt", "first")),
            part("Games", "Endless", 1, 1ULL << 50, Node::folder("Endless", Nodes { sample::pattern("endless.bin", 1ULL << 33, 1) })),
            part("Games", "Never", 2, 10, Node::text("Never.txt", "never")) };
        YoloDump dump(endless, folder, options, true);
        std::thread thread([&] { dump.run(); });
        while (dump.status().part < 2 || dump.status().done.bytes < 1000)
            std::this_thread::yield();
        dump.stop();
        thread.join();
        CHECK(exists(folder + "/Games/First.txt"));
        CHECK(!exists(folder + "/Games/Endless") && !exists(folder + "/Games/Endless.part") && !exists(folder + "/Games/Never.txt"));
        CHECK(finishedParts(folder) == std::set<std::string> { "Games/First" });
    }
}

static void testTree()
{
    std::vector<std::string> problems;
    opened = 0;
    const NodePtr root = yoloTree(sampleParts(), [&](const std::string& text) { problems.push_back(text); });
    CHECK(opened == 0);
    CHECK(root->children().size() == 1 && root->children()[0]->children().size() == 3);
    CHECK(find(root, "YOLO Dump/Games/Big/sub/b.bin")->size() == 1000000);
    CHECK(find(root, "YOLO Dump/Games/Big/a.bin")->size() == 2000000);
    CHECK(opened == 1);
    CHECK(find(root, "YOLO Dump/NAND/User/User.bin")->size() == 900000000);
    CHECK(problems.empty());
    for (const char* path : { "YOLO Dump/Games/Out of memory", "YOLO Dump/Games/Unreadable", "YOLO Dump/Extras/Nothing" }) {
        bool refused = false;
        try {
            find(root, path)->children();
        } catch (const Error&) {
            refused = true;
        }
        CHECK(refused);
    }
    CHECK(problems.size() == 3);
}

int main(int count, char** arguments)
{
    if (count > 1 && std::string(arguments[1]) == "serve") {
        const YoloParts parts = sampleParts();
        Sharing sharing;
        Sharing::Options options;
        options.root = yoloTree(parts, [](const std::string&) {});
        options.yolo = yoloJson(parts);
        options.ftp = false;
        options.httpPort = 0;
        options.code = "123456";
        sharing.start(std::move(options));
        std::cout << sharing.httpPort() << std::endl;
        while (!sharing.yoloDone() && std::cin.good())
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::cout << (sharing.yoloDone() ? "done" : "ended") << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(300)); // For the answer to arrive.
        return 0;
    }
    testCard(count > 1 ? arguments[1] : "build/yolo");
    testTree();
    std::printf(failed ? "%d checks failed\n" : "YOLO Dump: all good\n", failed);
    return failed != 0;
}
