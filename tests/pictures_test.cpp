// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opening a game's files to look at them: textures, pictures, archives and sounds, all made up here.
#include "packing.hpp"
#include "sample.hpp"

#include "../source/core/disk.hpp"
#include "../source/core/look.hpp"
#include "../source/core/player.hpp"

#include <cmath>
#include <cstdio>
#include <functional>

using namespace yadt;
using namespace packing;

static int failed = 0;
#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            failed++;                                                        \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);       \
        }                                                                    \
    } while (0)

static const Job job;

static std::string errorOf(const std::function<void()>& work)
{
    try {
        work();
    } catch (const Error& error) {
        return error.what();
    }
    return "";
}

static Bytes noise(std::size_t size, u64 seed)
{
    Bytes data(size);
    sample::Pattern(seed).read(0, data.data(), size);
    return data;
}

// Textures

/// Where each group of 16 bytes is among 512, by line and then by column, as the chips have it.
static const int switch1[8][4] = { { 0x000, 0x020, 0x100, 0x120 }, { 0x010, 0x030, 0x110, 0x130 }, { 0x040, 0x060, 0x140, 0x160 }, { 0x050, 0x070, 0x150, 0x170 },
    { 0x080, 0x0a0, 0x180, 0x1a0 }, { 0x090, 0x0b0, 0x190, 0x1b0 }, { 0x0c0, 0x0e0, 0x1c0, 0x1e0 }, { 0x0d0, 0x0f0, 0x1d0, 0x1f0 } };
static const int switch2[8][4] = { { 0x000, 0x040, 0x100, 0x140 }, { 0x010, 0x050, 0x110, 0x150 }, { 0x020, 0x060, 0x120, 0x160 }, { 0x030, 0x070, 0x130, 0x170 },
    { 0x080, 0x0c0, 0x180, 0x1c0 }, { 0x090, 0x0d0, 0x190, 0x1d0 }, { 0x0a0, 0x0e0, 0x1a0, 0x1e0 }, { 0x0b0, 0x0f0, 0x1b0, 0x1f0 } };

/// Puts lines of bytes into the chip's order. Goes through the blocks, unlike what it tests.
static Bytes scramble(const Bytes& in, u32 rowBytes, u32 rows, u32 slices, u32 blockHeight, u32 blockDepth, bool newer)
{
    const auto& places = newer ? switch2 : switch1;
    Bytes out;
    for (u32 z0 = 0; z0 < slices; z0 += blockDepth)
        for (u32 y0 = 0; y0 < rows; y0 += 8 * blockHeight)
            for (u32 x0 = 0; x0 < rowBytes; x0 += 64)
                for (u32 z = z0; z < z0 + blockDepth; z++)
                    for (u32 y1 = y0; y1 < y0 + 8 * blockHeight; y1 += 8) {
                        const std::size_t group = out.size();
                        out.resize(group + 512);
                        for (u32 y = 0; y < 8; y++)
                            for (u32 x = 0; x < 64; x++)
                                if (z < slices && y1 + y < rows && x0 + x < rowBytes)
                                    out[group + places[y][x / 16] + x % 16] = in[(u64(z) * rows + y1 + y) * rowBytes + x0 + x];
                    }
    return out;
}

struct Made {
    std::string name;
    u32 width, height, depth, layers, format, blockHeight; ///< The last as a power of two.
    Bytes data;
    u8 channels[4] = { 2, 3, 4, 5 };
    bool lines = false;
};

static Bytes bntx(const std::vector<Made>& textures, const char* platform)
{
    Bytes out;
    const auto put32 = [&out](std::size_t at, u32 value) { putLe<u32>(&out[at], value); };
    const auto put64 = [&out](std::size_t at, u64 value) { putLe<u64>(&out[at], value); };
    text(out, "BNTX");
    out.resize(0x40);
    out[0x0a] = 4;
    putLe<u16>(&out[0x0c], 0xfeff);
    std::memcpy(&out[0x20], platform, 4);
    put32(0x24, textures.size());
    put64(0x28, out.size());
    const std::size_t list = out.size();
    out.resize(list + 8 * textures.size());
    std::vector<std::size_t> starts;
    for (std::size_t i = 0; i < textures.size(); i++) {
        const Made& made = textures[i];
        const std::size_t name = out.size();
        appendLe<u16>(out, made.name.size());
        text(out, made.name);
        out.push_back(0);
        align(out, 8);
        const std::size_t at = out.size();
        starts.push_back(at);
        put64(list + 8 * i, at);
        text(out, "BRTI");
        out.resize(at + 0xa8);
        putLe<u16>(&out[at + 0x12], made.lines);
        out[at + 0x16] = 1;
        put32(at + 0x1c, made.format);
        put32(at + 0x24, made.width);
        put32(at + 0x28, made.height);
        put32(at + 0x2c, made.depth);
        put32(at + 0x30, made.layers);
        put32(at + 0x34, made.blockHeight);
        put32(at + 0x50, made.data.size());
        std::memcpy(&out[at + 0x58], made.channels, 4);
        put64(at + 0x60, name);
        put64(at + 0x70, at + 0xa0);
    }
    for (std::size_t i = 0; i < textures.size(); i++) {
        align(out, 0x200);
        put64(starts[i] + 0xa0, out.size());
        out.insert(out.end(), textures[i].data.begin(), textures[i].data.end());
    }
    align(out, 0x1000);
    put32(0x1c, out.size());
    return out;
}

static Bytes pixel(u8 r, u8 g, u8 b, u8 a) { return { r, g, b, a }; }

static Bytes firstPixel(u32 format, Bytes data, std::vector<u8> channels = { 2, 3, 4, 5 })
{
    Made made { "one", 1, 1, 1, 1, format, 0, {} };
    std::copy(channels.begin(), channels.end(), made.channels);
    data.resize(512);
    made.data = data;
    const auto textures = readBntx(Node::data("x", bntx({ made }, "Ounc")));
    return pictureOf(textures.at(0), 0, job).pixels;
}

static void order()
{
    struct Size { u32 width, height, depth, layers, blockHeight, blockDepth; };
    const Size sizes[] = { { 64, 64, 1, 1, 3, 1 }, { 300, 200, 1, 1, 4, 1 }, { 5, 3, 1, 1, 0, 1 }, { 16, 256, 1, 1, 5, 1 }, { 1, 1, 1, 1, 0, 1 }, { 33, 70, 1, 6, 2, 1 },
        { 20, 40, 2, 1, 1, 2 }, { 20, 40, 5, 1, 1, 4 }, { 20, 40, 7, 1, 1, 8 }, { 20, 40, 40, 1, 2, 16 } };
    for (const bool newer : { false, true })
        for (const auto& size : sizes) {
            Made made { "name", size.width, size.height, size.depth, size.layers, 0x0b06, size.blockHeight, {} };
            const std::size_t one = size.width * size.height * 4ULL * size.depth;
            std::vector<Bytes> wanted;
            for (u32 i = 0; i < size.layers; i++) {
                wanted.push_back(noise(one, i + size.width));
                const Bytes part = scramble(wanted.back(), size.width * 4, size.height, size.depth, 1 << size.blockHeight, size.blockDepth, newer);
                made.data.insert(made.data.end(), part.begin(), part.end());
                made.data.resize(made.data.size() + 0x200, 0xee); // The smaller sizes.
            }
            const auto textures = readBntx(Node::data("x", bntx({ made }, newer ? "Ounc" : "NX  ")));
            CHECK(textures.size() == 1 && textures[0].name == "name" && textures[0].switch2 == newer);
            CHECK(textures[0].pictures() == size.layers * size.depth);
            for (u32 i = 0; i < textures[0].pictures(); i++) {
                const Picture picture = pictureOf(textures[0], i, job);
                const std::size_t bytes = size.width * size.height * 4ULL;
                const Bytes& all = wanted[size.depth > 1 ? 0 : i];
                const u8* from = &all[size.depth > 1 ? i * bytes : 0];
                CHECK(picture.width == size.width && picture.height == size.height && picture.pixels.size() == bytes && !std::memcmp(picture.pixels.data(), from, bytes));
            }
            CHECK(!errorOf([&] { pictureOf(textures[0], textures[0].pictures(), job); }).empty());
        }
    // Line after line, each filled up to 32 bytes.
    Made lines { "lines", 3, 2, 1, 1, 0x0b01, 0, noise(64, 1) };
    lines.lines = true;
    const Picture picture = pictureOf(readBntx(Node::data("x", bntx({ lines }, "NX  ")))[0], 0, job);
    CHECK(!std::memcmp(&picture.pixels[0], &lines.data[0], 12) && !std::memcmp(&picture.pixels[12], &lines.data[32], 12));
}

static void formats()
{
    CHECK(firstPixel(0x0b01, { 1, 2, 3, 4 }) == pixel(1, 2, 3, 4));
    CHECK(firstPixel(0x0c06, { 1, 2, 3, 4 }) == pixel(3, 2, 1, 4));
    CHECK(firstPixel(0x0b01, { 1, 2, 3, 4 }, { 4, 3, 2, 1 }) == pixel(3, 2, 1, 255)); // The last is one.
    CHECK(firstPixel(0x0b01, { 1, 2, 3, 4 }, { 5, 5, 0, 2 }) == pixel(4, 4, 0, 1));
    CHECK(firstPixel(0x0b01, { 1, 2, 3, 4 }, { 0, 0, 0, 0 }) == pixel(1, 2, 3, 4));
    CHECK(firstPixel(0x0b01, { 1, 2, 3, 4 }, { 9, 0, 0, 0 }) == pixel(1, 2, 3, 4));
    CHECK(firstPixel(0x0201, { 77 }, { 2, 0, 0, 1 }) == pixel(77, 77, 77, 255));
    CHECK(firstPixel(0x0201, { 77 }, { 1, 1, 1, 2 }) == pixel(255, 255, 255, 77));
    CHECK(firstPixel(0x0901, { 77, 88 }, { 2, 3, 0, 1 }) == pixel(77, 88, 0, 255));
    CHECK(firstPixel(0x0701, { 0x00, 0xf8 }) == pixel(255, 0, 0, 255));
    CHECK(firstPixel(0x0801, { 0x00, 0xf8 }) == pixel(0, 0, 255, 255));
    CHECK(firstPixel(0x0501, { 0x1f, 0x80 }) == pixel(255, 0, 0, 255));
    CHECK(firstPixel(0x0501, { 0xe0, 0x03 }) == pixel(0, 255, 0, 0));
    CHECK(firstPixel(0x0301, { 0x21, 0x43 }) == pixel(17, 34, 51, 68));
    CHECK(firstPixel(0x0e01, { 0xff, 0x03, 0x00, 0xc0 }) == pixel(255, 0, 0, 255));
    CHECK(firstPixel(0x0e01, { 0x00, 0xfc, 0x0f, 0x00 }) == pixel(0, 255, 0, 0));
    CHECK(firstPixel(0x0202, { 0x81 }, { 2, 0, 0, 1 }) == pixel(1, 1, 1, 255)); // The lowest.
    CHECK(firstPixel(0x0202, { 0x7f }, { 2, 0, 0, 1 }) == pixel(255, 255, 255, 255));
    CHECK(firstPixel(0x0a01, { 0xff, 0x7f }) == pixel(127, 127, 127, 255) || firstPixel(0x0a01, { 0xff, 0x7f }) == pixel(128, 128, 128, 255));
    // Light: 1, 0.5, a quarter, and one that is transparent by half; then more than white and less than none.
    CHECK(firstPixel(0x1505, { 0x00, 0x3c, 0x00, 0x38, 0x00, 0x34, 0x00, 0x38 }) == pixel(255, 188, 137, 128));
    CHECK(firstPixel(0x1505, { 0x00, 0x44, 0x00, 0xc4, 0x00, 0x7e, 0x00, 0x3c }) == pixel(255, 0, 0, 255));
    CHECK(firstPixel(0x1905, { 0, 0, 0x80, 0x3f, 0, 0, 0, 0x3f, 0, 0, 0x80, 0x3e, 0, 0, 0x80, 0x3f }) == pixel(255, 188, 137, 255));
    CHECK(firstPixel(0x0f05, { 0xc0, 0x03, 0, 0 }) == pixel(255, 0, 0, 255));
    CHECK(firstPixel(0x0d05, { 0x00, 0x01, 0, 0x80 }) == pixel(255, 0, 0, 255)); // 256 / 512 * 2
    // BC1: red and blue in turn; three colors and nothing; BC4 with and without sign.
    CHECK(firstPixel(0x1a01, { 0x00, 0xf8, 0x1f, 0x00, 0x44, 0x44, 0x44, 0x44 }) == pixel(255, 0, 0, 255));
    CHECK(firstPixel(0x1a06, { 0x00, 0xf8, 0x1f, 0x00, 0x01, 0, 0, 0 }) == pixel(0, 0, 255, 255));
    CHECK(firstPixel(0x1a06, { 0x1f, 0x00, 0x00, 0xf8, 0x03, 0, 0, 0 }) == pixel(0, 0, 0, 0));
    CHECK(firstPixel(0x1d01, { 200, 100, 0, 0, 0, 0, 0, 0 }, { 2, 2, 2, 1 }) == pixel(200, 200, 200, 255));
    CHECK(firstPixel(0x1d02, { 0x81, 0x7f, 0, 0, 0, 0, 0, 0 }, { 2, 2, 2, 1 }) == pixel(0, 0, 0, 255));
    CHECK(firstPixel(0x1d02, { 0x81, 0x7f, 1, 0, 0, 0, 0, 0 }, { 2, 2, 2, 1 }) == pixel(255, 255, 255, 255));
    CHECK(firstPixel(0x1e02, { 0x81, 0x7f, 1, 0, 0, 0, 0, 0, 0x81, 0x7f }, { 2, 3, 0, 1 }) == pixel(255, 0, 0, 255));
    // ASTC with one color for the whole block.
    CHECK(firstPixel(0x3401, { 0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0, 0, 0xff, 0xff, 0, 0x80 }) == pixel(255, 0, 255, 128));
    CHECK(errorOf([] { firstPixel(0x2301, {}); }).find("format 0x2301") != std::string::npos);
    CHECK(formatName(0x2006) == "BC7" && formatName(0x1e02) == "BC5 with sign" && formatName(0x1505) == "RGBA16 float" && formatName(0x9901) == "format 0x9901");
}

static std::vector<Made> two()
{
    const Bytes data = noise(16 * 16 * 4, 9);
    return { { "Mario_Alb", 16, 16, 1, 1, 0x0b06, 1, scramble(data, 64, 16, 1, 2, 1, true) }, { "Mario_Nrm", 4, 4, 1, 1, 0x1e01, 0, Bytes(512, 7) } };
}

/// Files that are cut off or have wrong bytes in them may fail, but only with an Error.
static void damaged()
{
    const Bytes good = bntx(two(), "Ounc");
    const auto tryIt = [](const Bytes& data) {
        try {
            for (const auto& texture : readBntx(Node::data("x", data))) {
                describe(texture);
                if (u64(texture.width) * texture.height < 1 << 20)
                    for (u32 i = 0; i < std::min<u32>(texture.pictures(), 3); i++)
                        pictureOf(texture, i, job);
            }
        } catch (const Error&) {
        }
    };
    for (std::size_t size = 0; size < good.size(); size += size < 0x400 ? 1 : 97)
        tryIt(Bytes(good.begin(), good.begin() + size));
    const Bytes random = noise(4 * 30000, 77);
    for (std::size_t i = 0; i < random.size(); i += 4) {
        Bytes bad = good;
        for (std::size_t k = 0; k <= i % 3; k++)
            bad[getLe<u16>(&random[i]) % 0x300 + k] = random[i + 2 + k % 2];
        tryIt(bad);
    }
}

// Pictures

static void pictures()
{
    Picture picture;
    picture.width = 700;
    picture.height = 500;
    picture.pixels = noise(700 * 500 * 4, 3);
    const Bytes png = pngOf(picture);
    CHECK(isPicture(png));
    const Picture again = readPicture(png);
    CHECK(again.width == 700 && again.height == 500 && again.pixels == picture.pixels);
    std::fill(picture.pixels.begin(), picture.pixels.end(), 50);
    CHECK(pngOf(picture).size() < 10000 && readPicture(pngOf(picture)).pixels == picture.pixels);
    CHECK(!errorOf([&] { readPicture(Bytes(png.begin(), png.begin() + 1000)); }).empty());
    CHECK(!errorOf([&] { readPicture(Bytes(100, 1)); }).empty());
}

static void saving(const std::string& folder)
{
    auto textures = two();
    textures.push_back({ "unknown/format", 4, 4, 1, 1, 0x9901, 0, Bytes(512) });
    textures.push_back({ "cube", 4, 4, 1, 6, 0x0b01, 0, noise(6 * 512, 2) });
    Job saves;
    CopyOptions options;
    options.verify = true;
    const auto all = readBntx(Node::data("x", bntx(textures, "Ounc")));
    for (int i = 0; i < 2; i++) { // The second time over the first.
        CHECK(saveTextures(all, folder + "/a/b textures", options, saves) == 3);
        CHECK(saves.problems().size() == std::size_t(i + 1) && saves.problems()[0].find("unknown/format: ") == 0);
    }
    CHECK(saves.done == saves.total && saves.total && saves.filesDone == 8);
    const NodePtr saved = diskNode("x", folder + "/a/b textures");
    CHECK(measure(saved).files == 8); // Nothing else, such as checksums.
    CHECK(readPicture(find(saved, "Mario_Alb.png")->readAll()).pixels == noise(16 * 16 * 4, 9));
    CHECK(readPicture(find(saved, "cube/006.png")->readAll()).pixels == pictureOf(all[3], 5, job).pixels);
    Job none;
    CHECK(!errorOf([&] { saveTextures({ all[2] }, folder + "/c", options, none); }).empty());
}

// Opening files

/// Made with `zstd --train` from sentences. The number of a dictionary is behind its first four bytes.
static Bytes dictionary(u32 number)
{
    Bytes data = unhex(
        "37a430ec87d612001b10d84a920e0cc3300cc34ac91435c640a26493bddbde8f4b26800d3300000000ac18f500000004000000000080030000ba3e00"
        "0000000000d2f40e010308260000000000000000000000a44e030d0f0000000000000000000000000000010000000400000008000000776974682035"
        "2070617274733b66696c65206e756d6265722034206f6620746869732067616d652c207769746820362070612c207769746820382070617274733b66"
        "696c65206e756d6265722038206f6620746869732067616d652c20776974682039202c207769746820342070617274733b66696c65206e756d626572"
        "2039206f6620746869732067616d652c");
    putLe<u32>(&data[4], number);
    return data;
}

static Bytes zstdWith(const Bytes& data, const Bytes& dictionary)
{
    Bytes out(ZSTD_compressBound(data.size()));
    ZSTD_CCtx* context = ZSTD_createCCtx();
    out.resize(ZSTD_compress_usingDict(context, out.data(), out.size(), data.data(), data.size(), dictionary.data(), dictionary.size(), 3));
    ZSTD_freeCCtx(context);
    return out;
}

static Look look(const std::string& name, Bytes data, const Nodes& above = {}) { return lookInto(Node::data(name, std::move(data)), above, job); }

static void files()
{
    const Bytes textures = bntx(two(), "Ounc");
    Look one = look("a.bntx", textures);
    CHECK(one.kind == Look::Kind::Textures && one.textures.size() == 2 && describe(one.textures[0]) == "16 x 16, RGBA8" && one.textures[1].name == "Mario_Nrm");
    CHECK(look("none.bntx", bntx({}, "NX  ")).kind == Look::Kind::Unknown);

    // In a model, twice, and with something in between that only looks like textures.
    Bytes model;
    text(model, "FRES    ");
    model.resize(0x400000 - 0x200); // So that the textures go over the end of what is read at once.
    model.insert(model.end(), textures.begin(), textures.end());
    model.insert(model.end(), textures.begin(), textures.begin() + 0x50);
    align(model, 0x1000);
    model.insert(model.end(), textures.begin(), textures.end());
    for (const Look& found : { look("Mario.bfres", model), look("Mario.bfres.zs", zstd(model)), look("Mario.szs", zstd(zstd(model))) }) {
        CHECK(found.kind == Look::Kind::Textures && found.textures.size() == 4);
        CHECK(found.textures[3].name == "Mario_Nrm (2)");
        const Bytes wanted = noise(16 * 16 * 4, 9);
        CHECK(pictureOf(found.textures[0], 0, job).pixels == wanted && pictureOf(found.textures[2], 0, job).pixels == wanted);
    }
    const Look empty = look("Run.bfres", Bytes(model.begin(), model.begin() + 0x2000));
    CHECK(empty.kind == Look::Kind::Unknown && empty.about.find("models") != std::string::npos);

    // An archive with folders, as games have for what they show on the screen.
    const Bytes archive = sarc({ { "timg/__Combined.bntx", textures }, { "blyt/Title.bflyt", noise(50, 1) }, { "blyt/parts/A.bflyt", noise(60, 2) }, { "info", noise(70, 3) } });
    for (const Look& found : { look("Title.arc", archive), look("Title.szs", yaz0(archive)), look("Title.arc.zs", zstd(archive)) }) {
        CHECK(found.kind == Look::Kind::Folder && found.content->children().size() == 3);
        const NodePtr inside = find(found.content, "blyt/parts/A.bflyt");
        CHECK(inside && inside->readAll() == noise(60, 2));
        const NodePtr combined = find(found.content, "timg/__Combined.bntx");
        CHECK(combined && lookInto(combined, {}, job).textures.size() == 2);
        CHECK(measure(found.content).files == 4);
    }

    // With dictionaries, as in Tears of the Kingdom.
    const Bytes first = dictionary(1111), second = dictionary(2222);
    const NodePtr dictionaries = Node::data("ZsDic.pack.zs", zstd(sarc({ { "zs.zsdic", first }, { "pack.zsdic", second } })));
    const NodePtr inner = Node::folder("UI", Nodes { Node::data("Title.pack.zs", zstdWith(archive, second)) });
    const NodePtr romfs = Node::folder("romfs", Nodes { Node::folder("Pack", Nodes { dictionaries }), inner });
    const Look with = lookInto(inner->children()[0], { Node::folder("Game", Nodes { romfs }), romfs, inner }, job);
    CHECK(with.kind == Look::Kind::Folder && find(with.content, "info"));
    CHECK(errorOf([&] { lookInto(inner->children()[0], { inner }, job); }).find("dictionary") != std::string::npos);

    // What YADT does not know: packed ones can at least be had unpacked.
    CHECK(look("x.byml", noise(5000, 1)).kind == Look::Kind::Unknown);
    CHECK(look("empty", {}).kind == Look::Kind::Unknown && look("one", { 1 }).kind == Look::Kind::Unknown);
    const Look unpacked = look("x.byml.zs", zstd(noise(5000, 1)));
    CHECK(unpacked.kind == Look::Kind::Folder && unpacked.content->children().at(0)->name() == "x.byml" && unpacked.content->children()[0]->readAll() == noise(5000, 1));
    Bytes cut = zstd(archive);
    cut.resize(cut.size() / 2);
    CHECK(!errorOf([&] { look("cut.zs", cut); }).empty());

    Picture picture;
    picture.width = picture.height = 2;
    picture.pixels = noise(16, 1);
    const Look shown = look("a.png", pngOf(picture));
    CHECK(shown.kind == Look::Kind::Picture && readPicture(shown.content->readAll()).pixels == picture.pixels);

    Job stopped;
    stopped.cancel = true;
    bool stops = false;
    try {
        lookInto(Node::data("x", noise(100, 1)), {}, stopped);
    } catch (const Cancelled&) {
        stops = true;
    }
    CHECK(stops);
}

// Sounds

static Bytes wav(u32 rate, u32 channels, const std::function<double(double, u32)>& sound, double seconds)
{
    Bytes out;
    const u32 frames = static_cast<u32>(seconds * rate);
    text(out, "RIFF");
    appendLe<u32>(out, 0);
    text(out, "WAVELIST"); // Something in between.
    appendLe<u32>(out, 3);
    out.resize(out.size() + 4);
    text(out, "fmt ");
    appendLe<u32>(out, 16);
    appendLe<u16>(out, 1);
    appendLe<u16>(out, channels);
    appendLe<u32>(out, rate);
    appendLe<u32>(out, rate * channels * 2);
    appendLe<u16>(out, channels * 2);
    appendLe<u16>(out, 16);
    text(out, "data");
    appendLe<u32>(out, frames * channels * 2);
    for (u32 i = 0; i < frames; i++)
        for (u32 c = 0; c < channels; c++)
            appendLe<u16>(out, static_cast<u16>(static_cast<std::int16_t>(std::lround(sound(static_cast<double>(i) / rate, c) * 10000))));
    return out;
}

/// Notes when somebody reads backwards.
class Forward : public Reader {
public:
    Forward(ReaderPtr reader, int& back) : reader_(std::move(reader)), back_(back) {}
    void read(u64 offset, void* data, std::size_t size) override
    {
        back_ += offset < end_;
        end_ = offset + size;
        reader_->read(offset, data, size);
    }
private:
    ReaderPtr reader_;
    int& back_;
    u64 end_ = 0;
};

static void sounds()
{
    const auto tone = [](double time, u32 side) { return std::sin(time * 2 * 3.14159265358979 * (side ? 700 : 440)); };
    for (const u32 rate : { 48000u, 32000u, 44100u, 22050u })
        for (const u32 channels : { 1u, 2u }) {
            const NodePtr file = Node::data("x.wav", wav(rate, channels, tone, 2));
            int back = 0;
            Player player(Node::file("x.wav", file->size(), [&] { return std::make_unique<Forward>(file->open(), back); }));
            CHECK(player.rate() == rate && player.channels() == channels && std::fabs(player.length() - 2) < 0.001);
            std::vector<std::int16_t> all, piece(2 * 1000);
            while (const std::size_t count = player.read(piece.data(), 1000))
                all.insert(all.end(), piece.begin(), piece.begin() + 2 * count);
            CHECK(std::abs(static_cast<int>(all.size() / 2) - 96000) <= 2 && !back);
            double worst = 0;
            for (std::size_t i = 10; i + 10 < all.size() / 2; i++)
                for (u32 side = 0; side < 2; side++)
                    worst = std::max(worst, std::fabs(all[2 * i + side] - 10000 * tone(i / 48000.0, channels == 1 ? 0 : side)));
            CHECK(worst < (rate == 48000 ? 1 : rate > 30000 ? 20 : 60));
            player.moveTo(1);
            CHECK(std::fabs(player.position() - 1) < 0.001 && player.read(piece.data(), 1000) == 1000);
            CHECK(std::fabs(piece[200] - 10000 * tone(1 + 100 / 48000.0, 0)) < 60);
            player.moveTo(5);
            CHECK(player.read(piece.data(), 1000) == 0);
        }
    // Four channels: left and right twice.
    Player four(Node::data("x.wav", wav(48000, 4, [](double, u32 channel) { return channel == 0 ? 1.0 : channel == 3 ? 0.5 : 0.0; }, 0.1)));
    std::int16_t out[20];
    CHECK(four.read(out, 10) == 10 && out[0] == 5000 && out[1] == 2500);
    CHECK(!errorOf([] { Player(Node::data("x.wav", noise(100, 1))); }).empty());
    CHECK(!errorOf([] { Player(Node::data("x.wav", Bytes())); }).empty());
    Bytes mp3 = wav(48000, 2, tone, 0.1);
    mp3[0x20] = 0x55; // Another kind of samples in the WAV.
    CHECK(errorOf([&] { Player(Node::data("x.wav", mp3)); }).find("this kind") != std::string::npos);

    const Look plain = look("x.wav", wav(48000, 1, tone, 0.5));
    CHECK(plain.kind == Look::Kind::Sound && std::fabs(Player(plain.content).length() - 0.5) < 0.001);

    // A BFWAV with plain samples, alone and in an archive.
    Bytes bfwav;
    text(bfwav, "FWAV");
    for (const u32 value : { 0x0040feffu, 0x00010200u, 0u, 2u })
        appendLe<u32>(bfwav, value);
    for (const u32 value : { 0x7000u, 0x40u, 0x60u, 0x7001u, 0xa0u, 0x1008u })
        appendLe<u32>(bfwav, value);
    align(bfwav, 0x40);
    text(bfwav, "INFO");
    for (const u32 value : { 0x60u, 1u, 32000u, 0u, 1000u, 0u, 1u, 0x7100u, 0x0cu, 0x1f00u, 0u, 0u, 0u })
        appendLe<u32>(bfwav, value);
    bfwav.resize(0xa0);
    text(bfwav, "DATA");
    bfwav.resize(0xa8 + 2000, 1);
    putLe<u32>(&bfwav[0x0c], bfwav.size());
    const Look sound = look("Jump.bfwav", bfwav);
    CHECK(sound.kind == Look::Kind::Sound && sound.content->name() == "Jump.wav" && sound.about == "BFWAV, PCM 16 bit" && Player(sound.content).rate() == 32000);
    Bytes group;
    text(group, "FWAR");
    group.resize(0x40);
    group.insert(group.end(), bfwav.begin(), bfwav.end());
    align(group, 0x40);
    group.insert(group.end(), bfwav.begin(), bfwav.end());
    const Look archive = look("Jumps.bfwar", group);
    CHECK(archive.kind == Look::Kind::Folder && archive.content->children().size() == 2);
    CHECK(lookInto(archive.content->children()[1], {}, job).kind == Look::Kind::Sound);
    bfwav[0x48] = 9;
    CHECK(look("Jump.bfwav", bfwav).about.find("codec 9") != std::string::npos);
}

int main(int count, char** arguments)
{
    if (count != 2)
        return 2;
    order();
    formats();
    damaged();
    pictures();
    saving(arguments[1]);
    files();
    sounds();
    std::printf(failed ? "%d checks failed\n" : "Pictures, archives and sounds to look at: all good\n", failed);
    return failed ? 1 : 0;
}
