// SPDX-License-Identifier: GPL-3.0-or-later
// Tests of the parts that do not need a console. "core_test <folder>" also writes files there for
// files_test.py, which checks them with other programs.
#include "sample.hpp"

#include "../source/core/disk.hpp"
#include "../source/core/log.hpp"
#include "../source/core/nandnet.hpp"
#include "../source/core/output.hpp"
#include "../source/core/update.hpp"

#include <arpa/inet.h>
#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

using namespace yadt;

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        } \
    } while (0)
template <typename F>
static std::string errorOf(F run)
{
    try {
        run();
    } catch (const Error& error) {
        return error.what();
    }
    return "";
}

static std::string folder;

static bool exists(const std::string& path)
{
    struct stat info;
    return !stat(path.c_str(), &info);
}
static std::string textOf(const std::string& path)
{
    const auto node = diskNode("x", path);
    if (!node)
        return "";
    const Bytes data = node->readAll();
    return std::string(data.begin(), data.end());
}

static bool same(const NodePtr& a, const NodePtr& b)
{
    if (a->isFolder() != b->isFolder())
        return false;
    if (!a->isFolder())
        return a->size() == b->size() && a->readAll(1 << 28) == b->readAll(1 << 28);
    const Nodes one = a->children(), two = b->children();
    if (one.size() != two.size())
        return false;
    for (const auto& child : one) {
        const auto other = childOf(b, child->name());
        if (!other || !same(child, other)) {
            std::printf("differs: %s\n", child->name().c_str());
            return false;
        }
    }
    return true;
}

static void testText()
{
    CHECK(hex("\x01\xab", 2) == "01ab");
    CHECK(unhex("01AB") == Bytes({ 1, 0xab }));
    CHECK(unhex("0g").empty());
    CHECK(titleId(0x0100abcd00000800) == "0100ABCD00000800");
    CHECK(resultText(0x7d802) == "2002-1004 (0x7D802)");
    CHECK(!resultHint(0x7d802).empty());
    CHECK(safeName("Caf\xc3\xa9: A/B?", true) == "Cafe A B" || !safeName("Caf\xc3\xa9: A/B?", true).empty());
    for (const char c : safeName("Caf\xc3\xa9: A/B? \xe6\x97\xa5", true))
        CHECK(static_cast<u8>(c) < 0x80 && !std::strchr("/\\:*?\"<>|", c));
    CHECK(escapeName("a\xe6.txt") == "a%E6.txt");
    CHECK(sizeText(1610612736).find("1.5") == 0);
}

static void testHash()
{
    CHECK(hex(Sha256::of("abc", 3).data(), 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    Bytes data(100003);
    sample::Pattern(5).read(0, data.data(), data.size());
    Sha256 parts;
    for (std::size_t at = 0, step = 1; at < data.size(); at += step, step = step * 3 % 1000 + 1)
        parts.update(&data[at], std::min(step, data.size() - at));
    CHECK(parts.finish() == Sha256::of(data.data(), data.size()));
}

static void testNacp()
{
    const Nacp nacp = parseNacp(sample::nacp("Game", "1.2"));
    CHECK(nacp.displayVersion == "1.2");
    CHECK(nacp.best("ja") && nacp.best("ja")->name == "\xe3\x82\xab\xe3\x83\xbc");
    CHECK(nacp.best("de") && nacp.best("de")->name == "Game" && nacp.best("de")->publisher == "Maker");
    CHECK(iconLanguage("icon_AmericanEnglish.dat") == "en-us");
}

static void testArchives()
{
    const auto tree = sample::romfsTree(1);
    const auto image = sample::RomfsBuilder().build("romfs.bin", tree);
    CHECK(same(Node::folder("romfs", openRomfs(image)), tree));

    const Nodes files = { sample::pattern("a.nca", 1000, 1), Node::text("b.tik", "x"), sample::pattern("c.cnmt.nca", 70000, 2) };
    const auto nsp = nspOf("x.nsp", files);
    CHECK(same(Node::folder("a", openPfs0(nsp)), Node::folder("b", files)));
    CHECK(!errorOf([&] { openPfs0(tree->children()[2]->children()[0]); }).empty());
    CHECK(!errorOf([&] { openRomfs(sample::pattern("x", 100000, 3)); }).empty());

    // Damaged data must give an error, not a crash.
    const Bytes good = sample::RomfsBuilder().build("small", Node::folder("romfs", Nodes { Node::folder("a", Nodes { Node::text("b", "c") }),
        Node::text("d", "e"), Node::folder("f", Nodes { Node::folder("g", Nodes()), Node::text("h", "i") }) }))->readAll();
    for (u32 i = 0; i < 3000; i++) {
        Bytes bad = good;
        const std::size_t tables = getLe<u64>(&good[8]);
        for (int k = 0; k < 4; k++) {
            const std::size_t at = i < 500 ? i * 7 % 0x50 : tables + (i * 2654435761u + k * 97) % (bad.size() - tables);
            bad[at] = i * 31 + k * 57;
        }
        try {
            const auto root = Node::folder("romfs", openRomfs(Node::data("bad", bad)));
            const TreeSize size = measure(root, nullptr, nullptr);
            CHECK(size.files < 100000);
        } catch (const Error&) {
        }
    }

    // Reading a TAR from any place gives the same bytes.
    const auto tar = tarOf("x.tar", tree, "Name [1]");
    const Bytes whole = tar->readAll(1 << 28);
    const auto reader = tar->open();
    for (u64 at = 0; at < whole.size(); at += 199999) {
        Bytes part(std::min<u64>(3000, whole.size() - at));
        reader->read(at, part.data(), part.size());
        CHECK(!std::memcmp(part.data(), &whole[at], part.size()));
    }
    std::vector<std::string> problems;
    const auto damaged = Node::folder("x", Nodes { Node::text("a", "one"), sample::broken("b", 2000), Node::text("c", "two") });
    CHECK(!errorOf([&] { tarOf("x.tar", damaged, "x")->readAll(); }).empty());
    const Bytes kept = tarOf("x.tar", damaged, "x", nullptr, [&](const std::string& text) { problems.push_back(text); })->readAll();
    CHECK(problems.size() == 1 && problems[0].find("x/b") == 0);
    CHECK(kept.size() == tarOf("x.tar", damaged, "x")->size());
}

static void testCopy()
{
    const std::string to = folder + "/copy";
    const auto game = sample::game();
    const std::string name = dumpName(game.name, game.id, game.version);
    CHECK(name.find("[0400123412340000][v65536]") != std::string::npos);
    const auto node = Node::renamed(folderOf(game, {}), name);
    CopyOptions options;
    options.verify = true;
    Job job;
    const CopyResult result = copyTo(node, to, options, job);
    CHECK(job.problems().empty());
    CHECK(result.files > 600 && result.renamed == 3);
    CHECK(job.done == job.total);
    CHECK(textOf(to + "/" + name + "/SHA256SUMS").find("romfs/large.bin") != std::string::npos);
    CHECK(exists(to + "/" + name + "/game_switch2/romfs/Text/%E6%97%A5%E6%9C%AC%E8%AA%9E.txt"));
    CHECK(!exists(to + "/" + name + ".part"));
    CHECK(buildId(game.programs[0].exefs).compare(0, 8, "A0A1A2A3") == 0 || buildId(game.programs[0].exefs).compare(0, 8, "a0a1a2a3") == 0);

    // A second time in place of the first, with a file that cannot be read.
    const auto damaged = Node::folder(name, Nodes { Node::text("a", "one"), sample::broken("b", 2000), Node::folder("f", [] () -> Nodes { throw Error("No list"); }) });
    Job second;
    copyTo(damaged, to, options, second);
    CHECK(second.problems().size() == 2);
    CHECK(textOf(to + "/" + name + "/a") == "one");
    CHECK(!exists(to + "/" + name + "/b") && !exists(to + "/" + name + "/game_switch2"));
    CHECK(textOf(to + "/" + name + "/PROBLEMS.txt").find("b: Broken on purpose") != std::string::npos);

    // A cancelled one leaves the earlier dump as it was.
    Job cancelled;
    const auto stopping = Node::folder(name, Nodes { Node::text("a", "new"), Node::file("b", 5000000, [&cancelled]() -> ReaderPtr {
        cancelled.cancel = true;
        return std::make_unique<sample::Pattern>(1);
    }), Node::text("c", "more") });
    CHECK(errorOf([&] { copyTo(stopping, to, options, cancelled); }) == "Cancelled");
    CHECK(textOf(to + "/" + name + "/a") == "one");
    CHECK(!exists(to + "/" + name + ".part"));

    Job full;
    CopyOptions small;
    small.freeSpace = [](const std::string&) { return u64(1000); };
    CHECK(errorOf([&] { copyTo(node, to + "/none", small, full); }).find("space") != std::string::npos);

    // Single files.
    Job single;
    copyTo(tarOf("a.tar", damaged, "a", nullptr, [&single](const std::string& text) { single.problem(text); }), to, options, single);
    CHECK(exists(to + "/a.tar") && textOf(to + "/a.tar.PROBLEMS.txt").find("a/b") != std::string::npos);
    CHECK(textOf(to + "/a.tar.sha256").find("  a.tar") == 64);

    // Splitting.
    OutputFile split(to + "/split.bin", 100000);
    const Bytes data = sample::pattern("x", 350001, 6)->readAll();
    split.write(200000, &data[200000], 150001);
    split.write(0, &data[0], 200000);
    split.finish(data.size());
    CHECK(split.pieces().size() == 4);
    CHECK(textOf(to + "/split.bin.00") + textOf(to + "/split.bin.01") + textOf(to + "/split.bin.02") + textOf(to + "/split.bin.03")
        == std::string(data.begin(), data.end()));
}

/// Files that other programs check.
static void writeSamples()
{
    Job job;
    const auto game = sample::game();
    const std::string name = dumpName(game.name, game.id, game.version);
    const std::string to = folder + "/files";
    copyTo(tarOf("game.tar", folderOf(game, {}), name), to, {}, job);
    copyTo(Node::renamed(folderOf(game, {}), "plain"), to, {}, job);
    for (int program = 0; program < 2; program++) {
        const auto packages = packagesOf(game, program);
        copyTo(nupOf("raw" + std::to_string(program) + ".nup", packages, "en-us", job), to, {}, job);
        OutputFile out(to + "/packed" + std::to_string(program) + ".nup", 0);
        writeNup(out, packages, "en-us", job);
    }
    CHECK(job.problems().empty());
}

// Updates

struct FakeUpdate {
    UpdateInfo info;
    NodePtr nsp;
};
static FakeUpdate makeUpdate(bool ticket)
{
    FakeUpdate update;
    update.info.application = 0x0400123412340000;
    update.info.id = update.info.application | 0x800;
    update.info.version = 131072;
    update.info.name = "Caf\xc3\xa9 Racers";
    update.info.switch2 = true;
    update.info.requiredSystem = 1343225856;
    const auto content = [](const Bytes& data, u8 type) {
        UpdateContent content;
        const Hash hash = Sha256::of(data.data(), data.size());
        std::copy(hash.begin(), hash.begin() + 16, content.id.begin());
        content.size = data.size();
        content.type = type;
        return content;
    };
    Nodes files;
    std::vector<std::array<u8, 32>> hashes;
    const u8 types[] = { 1, 3, 2 };
    const u64 sizes[] = { 9000001, 200000, 4096 };
    for (int i = 0; i < 3; i++) {
        const Bytes data = sample::nca(sizes[i], i);
        update.info.contents.push_back(content(data, types[i]));
        hashes.push_back(Sha256::of(data.data(), data.size()));
        files.push_back(Node::data(hex(update.info.contents.back().id.data(), 16) + ".nca", data));
    }
    const Bytes meta = sample::nca(5000, 9);
    update.info.meta = content(meta, 0);
    hashes.push_back(Sha256::of(meta.data(), meta.size()));
    const std::string metaName = hex(update.info.meta.id.data(), 16);
    files.push_back(Node::data(metaName + ".cnmt.nca", meta));
    files.push_back(Node::text(metaName + ".cnmt.xml", updateXml(update.info, hashes)));
    if (ticket) {
        ContentId rights { 4, 0, 0x12, 0x34, 0x12, 0x34, 8, 0, 0, 0, 0, 0, 0, 0, 0, 9 };
        update.info.rights = { rights };
        files.push_back(sample::pattern(hex(rights.data(), 16) + ".tik", 0x2c0, 50));
        files.push_back(sample::pattern(hex(rights.data(), 16) + ".cert", 0x700, 51));
    }
    update.nsp = nspOf(updateFileName(update.info), files);
    return update;
}

class TestLink : public UpdateLink {
public:
    explicit TestLink(u16 port) : socket_(Socket::connect(htonl(INADDR_LOOPBACK), port, nullptr, 5)) {}
    Socket& socket() override { return socket_; }
private:
    Socket socket_;
};

static void testUpdates()
{
    for (const bool ticket : { true, false }) {
        const FakeUpdate update = makeUpdate(ticket);
        const UpdatePackage package(update.nsp);
        CHECK(package.info().id == update.info.id && package.info().version == update.info.version);
        CHECK(package.info().switch2 && package.info().requiredSystem == update.info.requiredSystem);
        CHECK(package.info().contents.size() == 3 && package.info().contents[1].type == 3);
        Job job;
        package.verify(job);
        CHECK(job.done == package.size());

        // The package plays the console that sends, and the receiver takes it apart.
        Traffic traffic;
        Server server;
        std::atomic<int> connections { 0 };
        bool drop = false;
        server.start(0, 4, [&](Socket& socket) {
            connections++;
            if (drop && connections == 1) { // Breaks off in the middle of the first file.
                std::thread cut([&] {
                    while (traffic.bytes < 2000000)
                        std::this_thread::yield();
                    shutdown(socket.file(), SHUT_RDWR);
                });
                try {
                    package.serve(socket, traffic);
                } catch (const Error&) {
                }
                cut.join();
                return;
            }
            package.serve(socket, traffic);
        });
        const auto connect = [&server] { return std::make_unique<TestLink>(server.port()); };
        const auto shared = sharedUpdate(update.info, connect);
        const Bytes data = shared->readAll(1 << 28);
        const Nodes files = openPfs0(Node::data(shared->name(), data));
        CHECK(same(Node::folder("a", files), Node::folder("b", openPfs0(update.nsp))));
        CHECK(connections == 1);
        // Also from the middle and backwards.
        const auto reader = shared->open();
        for (const u64 at : { u64(5000000), u64(100), u64(9100000), u64(300), data.size() - 3000 }) {
            Bytes part(3000);
            reader->read(at, part.data(), part.size());
            CHECK(!std::memcmp(part.data(), &data[at], part.size()));
        }
        drop = true;
        connections = 0;
        traffic.bytes = 0;
        CHECK(shared->readAll(1 << 28) == data);
        CHECK(connections == 2);

        // A console that refuses the ticket ends the session.
        if (ticket) {
            UpdateInfo other = update.info;
            other.rights[0][0] ^= 1;
            drop = false;
            const auto without = sharedUpdate(other, connect);
            const Nodes rest = openPfs0(Node::data(without->name(), without->readAll(1 << 28)));
            CHECK(rest.size() == 5);
            CHECK(same(rest[0], files[0]));
        }
        UpdateInfo wrong = update.info;
        wrong.version++;
        CHECK(!errorOf([&] { sharedUpdate(wrong, connect)->readAll(1 << 28); }).empty());
    }

    // What is no update, or damaged.
    const FakeUpdate update = makeUpdate(true);
    Nodes files = openPfs0(update.nsp);
    CHECK(!errorOf([&] { UpdatePackage(nspOf("x.nsp", Nodes(files.begin() + 1, files.end()))); }).empty());
    CHECK(!errorOf([&] { UpdatePackage(nspOf("x.nsp", Nodes { files[0], files[1] })); }).empty());
    Nodes named = files;
    named.erase(named.begin() + 4); // Without the XML the name counts.
    CHECK(errorOf([&] { UpdatePackage(nspOf("x.nsp", named)); }).find("name") != std::string::npos);
    CHECK(UpdatePackage(nspOf("x [0400123412340800][v131072].nsp", named)).info().version == 131072);
    CHECK(!errorOf([&] { UpdatePackage(nspOf("x [0400123412340000][v0].nsp", named)); }).empty());
    Bytes changed = files[0]->readAll();
    changed[5000] ^= 1;
    Nodes modified = files;
    modified[0] = Node::data(files[0]->name(), changed);
    CHECK(errorOf([&] { Job job; UpdatePackage(nspOf("x.nsp", modified)).verify(job); }).find("damaged") != std::string::npos);

    Job job;
    copyTo(update.nsp, folder + "/files", {}, job);
}

int main(int count, char** arguments)
{
    folder = count > 1 ? arguments[1] : "/tmp/yadt-test";
    makeFolders(folder);
    openLog(folder + "/log.txt");
    testText();
    testHash();
    testNacp();
    testArchives();
    testCopy();
    testUpdates();
    writeSamples();
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
