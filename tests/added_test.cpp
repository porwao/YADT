// SPDX-License-Identifier: GPL-3.0-or-later
//
// Telling a game's own program files from those that kaiHEN and its plugins add.
//
//   added_test <folder>     used as a made-up SD card
#include "sample.hpp"

#include "../source/core/added.hpp"
#include "../source/core/output.hpp"

#include <cstdio>
#include <fstream>

using namespace yadt;

static int failed = 0;
#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            failed++;                                                        \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);       \
        }                                                                    \
    } while (0)

static void put(const std::string& path, const std::string& text)
{
    makeFolders(path.substr(0, path.rfind('/')));
    std::ofstream(path) << text;
}

static Nodes files(const std::vector<std::pair<std::string, std::string>>& modules)
{
    Bytes main(0x100);
    std::memcpy(main.data(), "NSO0", 4);
    main[0x40] = 0xab;
    main[0x41] = 0xcd;
    Nodes nodes = { Node::data("main", main), Node::text("main.npdm", "META") };
    for (const auto& module : modules)
        nodes.push_back(Node::text(module.first, module.second));
    return nodes;
}

int main(int argc, char** argv)
{
    if (argc < 2)
        return 2;
    const std::string card = std::string(argv[1]) + "/one", other = std::string(argv[1]) + "/two", bare = std::string(argv[1]) + "/three";
    removeAll(argv[1]);
    using Names = std::set<std::string>;

    // Without kaiHEN's own file there is no telling, unless the game has no such module at all.
    makeFolders(bare);
    CHECK(findAdded(files({}), bare).doubt.empty() && findAdded(files({}), bare).names.empty());
    CHECK(!findAdded(files({ { "subsdk0", "game" } }), bare).doubt.empty());

    put(card + "/kaihen/bin/attach/subsdk", "NSO0 kaihen");
    put(card + "/SaltySD/core.nso", "NSO0 salty");
    put(card + "/tools/thing/plugins/0400123412340000/one.nso", "NSO0 plugin");
    AddedModules added = findAdded(files({ { "subsdk0", "game" }, { "subsdk1", "NSO0 kaihen" } }), card);
    CHECK(added.names == Names({ "subsdk1" }) && added.doubt.empty());
    added = findAdded(files({ { "subsdk0", "game" }, { "subsdk1", "NSO0 kaihen" }, { "subsdk2", "NSO0 salty" }, { "subsdk3", "NSO0 plugin" } }), card);
    CHECK(added.names == Names({ "subsdk1", "subsdk2", "subsdk3" }) && added.doubt.empty());
    // The game's own ones stay, whatever they are.
    added = findAdded(files({ { "subsdk0", "game" }, { "subsdk1", "more" } }), card);
    CHECK(added.names.empty() && added.doubt.empty());

    put(other + "/kaihen/bin/attach/subsdk", "NSO0 kaihen");
    added = findAdded(files({ { "subsdk0", "NSO0 kaihen" }, { "subsdk1", "NSO0 unknown" } }), other);
    CHECK(added.names == Names({ "subsdk0" }) && added.doubt.find("subsdk1") == 0);

    CHECK(patchesFor(files({}), card).empty());
    put(card + "/kaihen/exefs_patches/no logo/ABCD.ips", "PATCH");
    put(card + "/kaihen/exefs_patches/no logo/ABCE.ips", "PATCH");
    put(card + "/kaihen/exefs_patches/no logo/abcd00.ips32", "PATCH");
    put(card + "/kaihen/exefs_patches/no logo/abcd.txt", "PATCH");
    put(card + "/kaihen/exefs_patches/no logo/ab.ips", "PATCH");
    CHECK(patchesFor(files({}), card).size() == 2);

    std::printf("added: %s\n", failed ? "FAILED" : "all good");
    return failed != 0;
}
