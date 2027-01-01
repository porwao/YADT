// SPDX-License-Identifier: GPL-3.0-or-later
//
// Looking for a file in a dump, and saving only that.
//
//   browse_test <folder>     used as a made-up SD card
#include "sample.hpp"

#include "../source/core/browse.hpp"
#include "../source/core/output.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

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

static void order()
{
    std::string names;
    for (const auto& node : inOrder({ Node::text("b.txt", ""), Node::text("A.txt", ""), Node::folder("z", Nodes()), Node::text("a.bin", ""), Node::folder("M", Nodes()),
             Node::text("\xe3\x82\xab", "") }))
        names += node->name() + "|";
    CHECK(names == "M|z|a.bin|A.txt|b.txt|\xe3\x82\xab|");
    CHECK(inOrder({}).empty());
}

/// Counts what can be reached by opening groups, in order. `depth`: how many have to be opened.
static std::size_t reach(std::size_t first, std::size_t count, std::size_t& next, std::size_t depth, std::size_t& deepest)
{
    const auto groups = groupsOf(count);
    deepest = std::max(deepest, depth);
    CHECK(groups.size() <= GroupSize && groups.size() != 1);
    if (groups.empty()) {
        CHECK(count <= MostEntries && first == next);
        next += count;
        return count;
    }
    std::size_t reached = 0;
    for (const auto& group : groups)
        reached += reach(first + group.first, group.second - group.first, next, depth + 1, deepest);
    return reached;
}

static void groups()
{
    for (const std::size_t count : { 0, 1, 199, 200, 201, 250, 9999, 10000, 10001, 23456, 1000000, 1000001 }) {
        std::size_t next = 0, deepest = 0;
        CHECK(reach(0, count, next, 0, deepest) == count);
        CHECK(deepest <= (count <= 200 ? 0u : count <= 10000 ? 1u : count <= 1000000 ? 2u : 3u));
    }
}

static void saving(const std::string& card)
{
    CHECK(folderForPicked({ "Farm Life [0400123412360000][v65536]", "game", "romfs" }) == "Files/Farm Life [0400123412360000][v65536]/game/romfs");
    CHECK(folderForPicked({ "a:b", "..", "\xc3\xa9", "dot." }) == "Files/a%3Ab/.%2E/%C3%A9/dot%2E"); // Never out of the folder.

    removeAll(card);
    const NodePtr file = Node::text("text.msg", "hello"), folder = Node::folder("data", Nodes { file, Node::text("other.msg", "more") });
    const auto save = [&](const NodePtr& node, const std::vector<std::string>& path) {
        Job job;
        return copyTo(node, card + "/" + folderForPicked(path), {}, job);
    };
    const std::string romfs = card + "/Files/Game/romfs";
    CHECK(save(file, { "Game", "romfs", "data" }).path == romfs + "/data/text.msg" && textOf(romfs + "/data/text.msg") == "hello");
    CHECK(exists(romfs + "/data/text.msg.sha256") && !exists(romfs + "/data/other.msg"));
    // The next one goes next to it, and the same one again takes its place.
    save(Node::text("third.msg", "3"), { "Game", "romfs", "data" });
    save(Node::text("text.msg", "again"), { "Game", "romfs", "data" });
    CHECK(textOf(romfs + "/data/text.msg") == "again" && textOf(romfs + "/data/third.msg") == "3" && !exists(romfs + "/data/text.msg.part"));
    // The whole folder does not touch what lies next to it.
    save(Node::text("beside.bin", "b"), { "Game", "romfs" });
    CHECK(save(folder, { "Game", "romfs" }).files == 2);
    CHECK(textOf(romfs + "/data/text.msg") == "hello" && textOf(romfs + "/data/other.msg") == "more" && textOf(romfs + "/beside.bin") == "b" && exists(romfs + "/data/SHA256SUMS"));
    // One that cannot be read leaves nothing behind that looks right.
    Job job;
    bool refused = false;
    try {
        copyTo(sample::broken("broken.bin", 100), romfs, {}, job);
    } catch (const Error&) {
        refused = true;
    }
    CHECK((refused && !exists(romfs + "/broken.bin")) || exists(romfs + "/broken.bin.PROBLEMS.txt"));
    CHECK(!exists(romfs + "/broken.bin.part"));
    // If nothing in a folder can be read, what was saved before stays.
    for (const NodePtr& unreadable : { Node::folder("data", []() -> Nodes { throw Error("No list"); }), Node::folder("data", Nodes { sample::broken("text.msg", 5) }) }) {
        std::string error;
        Job again;
        try {
            copyTo(unreadable, romfs, {}, again);
        } catch (const Error& thrown) {
            error = thrown.what();
        }
        CHECK(error.find("Nothing could be read. ") == 0 && textOf(romfs + "/data/other.msg") == "more" && !exists(romfs + "/data.part"));
    }
    // An empty folder is no problem, and one with a damaged file has the others.
    CHECK(save(Node::folder("empty", Nodes()), { "Game" }).files == 0 && exists(card + "/Files/Game/empty"));
    CHECK(save(Node::folder("half", Nodes { sample::broken("a", 5), Node::text("b", "b") }), { "Game" }).files == 1 && exists(card + "/Files/Game/half/PROBLEMS.txt"));
    removeAll(card);
}

static void neighbours()
{
    Nodes files { Node::folder("x.bntx", Nodes()) };
    for (const char* name : { "a.bntx.zs", "b.bntx", "C.BNTX", "d", "e.bntx.zs", "f.zs", "g.bntx", "h" })
        files.push_back(Node::text(name, ""));
    const auto next = [&](std::size_t from, bool forward) {
        const auto found = neighbour(files, from, forward);
        return found ? static_cast<int>(*found) : -1;
    };
    CHECK(next(1, true) == 5 && next(5, true) == -1 && next(5, false) == 1 && next(1, false) == -1);
    CHECK(next(2, true) == 3 && next(3, true) == 7 && next(7, true) == -1 && next(7, false) == 3 && next(2, false) == -1);
    CHECK(next(4, true) == 8 && next(8, false) == 4 && next(6, true) == -1 && next(6, false) == -1);
}

int main(int count, char** arguments)
{
    if (count != 2)
        return 2;
    order();
    groups();
    neighbours();
    saving(arguments[1]);
    std::printf("%s\n", failed ? "Some checks failed" : "Browse: all good");
    return failed != 0;
}
