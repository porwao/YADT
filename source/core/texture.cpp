// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the fields of a BNTX mean is known from BntxLibrary and Switch Toolbox by KillzXGaming and from
// AboodXD's BNTX Extractor; the order of the pixels on Switch 1 from tegra_swizzle by ScanMountGoat,
// and on Switch 2 from Mesa's driver for newer chips of NVIDIA.
#include "texture.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "../../lib/pictures/bcdec.h"
// Wrong blocks in a damaged file must not end the app.
#define BASISU_ASSERT(condition) ((void)0)
#define BASISU_ASSERT_CALLER_ERROR() ((void)0)
#include "../../lib/pictures/android_astc_decomp.cpp"
#pragma GCC diagnostic pop

namespace yadt {

namespace {

constexpr u32 MostTextures = 0x10000, MostLayers = 4096;

enum Kind { Unorm = 1, Snorm = 2, Uint = 3, Sint = 4, Float = 5, Srgb = 6, Depth = 7, Ufloat = 10 };

struct Format {
    u8 number;
    const char* name;
    u8 bytes;         ///< Of a pixel, or of a block of them.
    u8 width, height; ///< Of a block. 1: single pixels.
    /// The channels of a pixel from the lowest bit on, as in the name of the format, and their bits.
    const char* order;
    u8 bits[4];
};
constexpr u8 FirstBc = 0x1a, LastBc = 0x20, FirstAstc = 0x2d;
constexpr Format formats[] = {
    { 0x02, "R8", 1, 1, 1, "R", { 8 } },
    { 0x03, "RGBA4", 2, 1, 1, "RGBA", { 4, 4, 4, 4 } },
    { 0x05, "RGB5A1", 2, 1, 1, "RGBA", { 5, 5, 5, 1 } },
    { 0x06, "A1BGR5", 2, 1, 1, "ABGR", { 1, 5, 5, 5 } },
    { 0x07, "RGB565", 2, 1, 1, "BGR", { 5, 6, 5 } }, // The tools agree on this order, against the name.
    { 0x08, "BGR565", 2, 1, 1, "RGB", { 5, 6, 5 } },
    { 0x09, "RG8", 2, 1, 1, "RG", { 8, 8 } },
    { 0x0a, "R16", 2, 1, 1, "R", { 16 } },
    { 0x0b, "RGBA8", 4, 1, 1, "RGBA", { 8, 8, 8, 8 } },
    { 0x0c, "BGRA8", 4, 1, 1, "BGRA", { 8, 8, 8, 8 } },
    { 0x0d, "RGB9E5", 4, 1, 1, "", {} },
    { 0x0e, "RGB10A2", 4, 1, 1, "RGBA", { 10, 10, 10, 2 } },
    { 0x0f, "RG11B10F", 4, 1, 1, "RGB", { 11, 11, 10 } },
    { 0x12, "RG16", 4, 1, 1, "RG", { 16, 16 } },
    { 0x14, "R32", 4, 1, 1, "R", { 32 } },
    { 0x15, "RGBA16", 8, 1, 1, "RGBA", { 16, 16, 16, 16 } },
    { 0x17, "RG32", 8, 1, 1, "RG", { 32, 32 } },
    { 0x19, "RGBA32", 16, 1, 1, "RGBA", { 32, 32, 32, 32 } },
    { 0x1a, "BC1", 8, 4, 4, "RGBA", {} },
    { 0x1b, "BC2", 16, 4, 4, "RGBA", {} },
    { 0x1c, "BC3", 16, 4, 4, "RGBA", {} },
    { 0x1d, "BC4", 8, 4, 4, "R", {} },
    { 0x1e, "BC5", 16, 4, 4, "RG", {} },
    { 0x1f, "BC6H", 16, 4, 4, "RGB", {} },
    { 0x20, "BC7", 16, 4, 4, "RGBA", {} },
    { 0x2d, "ASTC 4x4", 16, 4, 4, "RGBA", {} },
    { 0x2e, "ASTC 5x4", 16, 5, 4, "RGBA", {} },
    { 0x2f, "ASTC 5x5", 16, 5, 5, "RGBA", {} },
    { 0x30, "ASTC 6x5", 16, 6, 5, "RGBA", {} },
    { 0x31, "ASTC 6x6", 16, 6, 6, "RGBA", {} },
    { 0x32, "ASTC 8x5", 16, 8, 5, "RGBA", {} },
    { 0x33, "ASTC 8x6", 16, 8, 6, "RGBA", {} },
    { 0x34, "ASTC 8x8", 16, 8, 8, "RGBA", {} },
    { 0x35, "ASTC 10x5", 16, 10, 5, "RGBA", {} },
    { 0x36, "ASTC 10x6", 16, 10, 6, "RGBA", {} },
    { 0x37, "ASTC 10x8", 16, 10, 8, "RGBA", {} },
    { 0x38, "ASTC 10x10", 16, 10, 10, "RGBA", {} },
    { 0x39, "ASTC 12x10", 16, 12, 10, "RGBA", {} },
    { 0x3a, "ASTC 12x12", 16, 12, 12, "RGBA", {} },
    { 0x3b, "BGR5A1", 2, 1, 1, "BGRA", { 5, 5, 5, 1 } },
};

const Format* formatOf(u32 number)
{
    for (const auto& format : formats)
        if (format.number == number >> 8)
            return &format;
    return nullptr;
}

u32 upTo(u32 value, u32 by) { return (value + by - 1) / by; }

/// Where the pixels of a texture are in the memory of the graphics chip: in groups of 64 bytes by 8
/// lines, several of which are stacked to a block.
struct Layout {
    u64 rowBytes;
    u32 rows, blockHeight, blockDepth;
    bool switch2;

    u64 blockSize() const { return 512ULL * blockHeight * blockDepth; }
    u64 blocksInRow() const { return (rowBytes + 63) / 64; }
    /// Of as many slices as a block has.
    u64 sliceSize() const { return upTo(rows, 8 * blockHeight) * blocksInRow() * blockSize(); }
    /// `x` in bytes, at a multiple of 16: so many are always together.
    u64 at(u64 x, u32 y, u32 z) const
    {
        const u32 lines = 8 * blockHeight;
        const u64 group = z / blockDepth * sliceSize() + z % blockDepth * 512ULL * blockHeight + y / lines * blocksInRow() * blockSize() + y % lines / 8 * 512ULL + x / 64 * blockSize();
        const u64 half = x % 64 / 32 * 256, quarter = x % 32 / 16;
        return group + half + (switch2 ? y % 8 / 4 * 128 + quarter * 64 + y % 4 * 16 : y % 8 / 2 * 64 + quarter * 32 + y % 2 * 16);
    }
};

Layout layoutOf(const Texture& texture, const Format& format)
{
    Layout layout;
    layout.rowBytes = u64(upTo(texture.width, format.width)) * format.bytes;
    layout.rows = upTo(texture.height, format.height);
    layout.switch2 = texture.switch2;
    layout.blockHeight = 1u << std::min<u32>(texture.blockHeight, 5);
    while (layout.blockHeight > 1 && layout.rows <= layout.blockHeight / 2 * 8)
        layout.blockHeight /= 2;
    layout.blockDepth = 1;
    while (layout.blockDepth < 16 && texture.depth + texture.depth / 2 >= layout.blockDepth * 2)
        layout.blockDepth *= 2;
    return layout;
}

/// The bytes of one picture, line after line.
Bytes inOrder(const Texture& texture, const Format& format, u32 index)
{
    const Layout layout = layoutOf(texture, format);
    const u32 layer = texture.depth > 1 ? 0 : index, slice = texture.depth > 1 ? index : 0;
    const u64 layerSize = texture.size / texture.layers;
    Bytes out(layout.rowBytes * layout.rows);

    u64 from = texture.start + layer * layerSize, size;
    const u64 pitch = alignUp(layout.rowBytes, 32);
    if (texture.inOrder) {
        size = pitch * layout.rows;
        from += slice * size;
    } else {
        size = layout.sliceSize();
        from += slice / layout.blockDepth * size;
    }
    // At the very end, what only fills up a block may be missing.
    const u64 end = std::min(texture.start + texture.size, texture.file->size());
    if (from >= end)
        throw Error("The texture is damaged: its file ends before it");
    Bytes in(size);
    texture.file->open()->read(from, in.data(), std::min(size, end - from));

    for (u32 y = 0; y < layout.rows; y++) {
        u8* line = &out[y * layout.rowBytes];
        if (texture.inOrder)
            std::memcpy(line, &in[y * pitch], layout.rowBytes);
        else
            for (u64 x = 0; x < layout.rowBytes; x += 16)
                std::memcpy(line + x, &in[layout.at(x, y, slice % layout.blockDepth)], std::min<u64>(16, layout.rowBytes - x));
    }
    return out;
}

u8 toByte(float value) { return static_cast<u8>(std::min(std::max(value, 0.0f), 1.0f) * 255 + 0.5f); } // Not a number: 0.

/// Light as a number without a limit, made into what a screen shows. Brighter than white is white.
u8 lightToByte(float value)
{
    value = std::min(std::max(value, 0.0f), 1.0f);
    return toByte(value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1 / 2.4f) - 0.055f);
}

/// Numbers with a floating point of less than 32 bits: five for the exponent, and a sign only with 16.
float smallFloat(u32 value, u32 bits)
{
    const u32 digits = bits == 16 ? 10 : bits - 5;
    const u32 rest = value & ((1u << digits) - 1);
    const int exponent = value >> digits & 31;
    if (exponent == 31)
        return rest ? 0.0f : 1e9f;
    const float size = std::ldexp(static_cast<float>(exponent ? rest | 1u << digits : rest), std::max(exponent, 1) - 15 - static_cast<int>(digits));
    return bits == 16 && value >> 15 & 1 ? -size : size;
}

float fromBits(u32 value)
{
    float number;
    std::memcpy(&number, &value, 4);
    return number;
}

/// One channel as a byte to look at.
u8 channelByte(u32 value, u32 bits, u32 kind)
{
    const u32 most = bits == 32 ? ~0u : (1u << bits) - 1;
    switch (kind) {
    case Float:
    case Ufloat:
        return lightToByte(bits == 32 ? fromBits(value) : smallFloat(value, bits));
    case Depth:
        return toByte(bits == 32 ? fromBits(value) : static_cast<float>(value) / most);
    case Snorm:
    case Sint: { // The middle is zero.
        const u32 half = 1u << (bits - 1);
        return toByte(static_cast<float>(value ^ half) / most);
    }
    default:
        return bits == 8 ? value : toByte(static_cast<float>(value) / most);
    }
}

/// Puts a pixel together from the four channels of the format.
class Chooser {
public:
    Chooser(const Texture& texture, const Format& format)
    {
        std::copy(std::begin(texture.channels), std::end(texture.channels), from_);
        // Without any choice, or in a file that is damaged there.
        if (std::all_of(from_, from_ + 4, [](u8 c) { return c == 0; }) || std::any_of(from_, from_ + 4, [](u8 c) { return c > 5; }))
            for (u8 i = 0; i < 4; i++)
                from_[i] = i + 2;
        // What has red only is a mask or a height: easier to see in gray.
        const bool none = (from_[1] == 0 || from_[1] == 3) && (from_[2] == 0 || from_[2] == 4);
        if (!std::strcmp(format.order, "R") && from_[0] == 2 && none)
            from_[1] = from_[2] = 2;
    }
    void put(const u8 (&in)[4], u8* out) const
    {
        const u8 all[6] = { 0, 255, in[0], in[1], in[2], in[3] };
        for (int i = 0; i < 4; i++)
            out[i] = all[from_[i]];
    }
private:
    u8 from_[4];
};

void readPixels(const Bytes& in, const Format& format, u32 kind, const Chooser& chooser, Picture& out)
{
    const std::size_t count = static_cast<std::size_t>(out.width) * out.height;
    for (std::size_t i = 0; i < count; i++) {
        const u8* from = &in[i * format.bytes];
        u8 channels[4] = { 0, 0, 0, 255 };
        if (!*format.order) { // Three channels that share their exponent.
            const u32 value = getLe<u32>(from);
            for (int c = 0; c < 3; c++)
                channels[c] = lightToByte(std::ldexp(static_cast<float>(value >> (9 * c) & 511), static_cast<int>(value >> 27) - 24));
        } else
            for (u32 c = 0, bit = 0; format.order[c]; bit += format.bits[c++]) {
                const u32 bits = format.bits[c];
                u32 value = 0;
                for (u32 b = bit / 8; b * 8 < bit + bits; b++)
                    value |= b * 8 >= bit ? u32(from[b]) << (b * 8 - bit) : u32(from[b]) >> (bit - b * 8);
                value &= bits == 32 ? ~0u : (1u << bits) - 1;
                const int place = format.order[c] == 'R' ? 0 : format.order[c] == 'G' ? 1 : format.order[c] == 'B' ? 2 : 3;
                channels[place] = place == 3 && (kind == Float || kind == Ufloat) ? toByte(bits == 32 ? fromBits(value) : smallFloat(value, bits)) : channelByte(value, bits, kind);
            }
        chooser.put(channels, &out.pixels[i * 4]);
    }
}

/// BC4, and each half of BC5: two values, those between them, and which one each pixel has. Not from
/// bcdec: with a sign, that needs a `char` with one, which the console's compiler does not have.
void readOneChannel(const u8* in, bool withSign, u8 (&out)[12 * 12][4], int channel)
{
    const auto number = [withSign](u8 value) { return withSign ? std::max(static_cast<std::int8_t>(value) / 127.0f, -1.0f) : value / 255.0f; };
    float values[8] = { number(in[0]), number(in[1]), 0, 0, 0, 0, withSign ? -1.0f : 0.0f, 1.0f };
    const int between = (withSign ? static_cast<std::int8_t>(in[0]) > static_cast<std::int8_t>(in[1]) : in[0] > in[1]) ? 6 : 4;
    for (int i = 1; i <= between; i++)
        values[1 + i] = (values[0] * (between + 1 - i) + values[1] * i) / (between + 1);
    u64 which = getLe<u64>(in) >> 16;
    for (int i = 0; i < 16; i++, which >>= 3)
        out[i][channel] = toByte(withSign ? (values[which & 7] + 1) / 2 : values[which & 7]);
}

/// Unpacks one block to pixels with four channels, without gaps between its lines.
void readBlock(const u8* in, const Format& format, u32 kind, u8 (&out)[12 * 12][4])
{
    if (format.number >= FirstAstc) {
        basisu_astc::astc::decompress_ldr(&out[0][0], in, kind == Srgb, format.width, format.height, false);
        return;
    }
    float light[16][3];
    switch (format.number) {
    case 0x1a:
        bcdec_bc1(in, out, 16);
        return;
    case 0x1b:
        bcdec_bc2(in, out, 16);
        return;
    case 0x1c:
        bcdec_bc3(in, out, 16);
        return;
    case 0x20:
        bcdec_bc7(in, out, 16);
        return;
    case 0x1f:
        bcdec_bc6h_float(in, light, 12, kind == Float); // The distance in floats, unlike the others.
        for (int i = 0; i < 16; i++) {
            for (int c = 0; c < 3; c++)
                out[i][c] = lightToByte(light[i][c]);
            out[i][3] = 255;
        }
        return;
    default: // BC4 and BC5
        for (auto& pixel : out)
            pixel[0] = pixel[1] = pixel[2] = 0, pixel[3] = 255;
        readOneChannel(in, kind == Snorm, out, 0);
        if (format.number == 0x1e)
            readOneChannel(in + 8, kind == Snorm, out, 1);
    }
}

void readBlocks(const Bytes& in, const Format& format, u32 kind, const Chooser& chooser, Picture& out, const Job& job)
{
    const u32 across = upTo(out.width, format.width), down = upTo(out.height, format.height);
    u8 block[12 * 12][4];
    for (u32 by = 0; by < down; by++) {
        job.check();
        for (u32 bx = 0; bx < across; bx++) {
            readBlock(&in[(u64(by) * across + bx) * format.bytes], format, kind, block);
            const u32 left = bx * format.width, top = by * format.height;
            for (u32 y = 0; y < format.height && top + y < out.height; y++)
                for (u32 x = 0; x < format.width && left + x < out.width; x++)
                    chooser.put(block[y * format.width + x], &out.pixels[(u64(top + y) * out.width + left + x) * 4]);
        }
    }
}

/// Reads parts of a file that it describes itself, so any number in it can be wrong.
class Checked {
public:
    Checked(const NodePtr& file, u64 start) : reader_(file->open()), start_(start), size_(file->size() - std::min(start, file->size())) {}
    Bytes get(u64 at, u64 size)
    {
        if (at > size_ || size > size_ - at)
            throw Error("The textures are damaged");
        Bytes data(size);
        if (size)
            reader_->read(start_ + at, data.data(), size);
        return data;
    }
private:
    ReaderPtr reader_;
    u64 start_, size_;
};

constexpr u64 HeadSize = 0x40;

} // namespace

std::string formatName(u32 format)
{
    const Format* known = formatOf(format);
    if (!known) {
        char text[32];
        std::snprintf(text, sizeof(text), "format 0x%04x", static_cast<unsigned>(format));
        return text;
    }
    const u32 kind = format & 0xff;
    return std::string(known->name) + (kind == Snorm ? " with sign" : kind == Float && known->width == 1 && known->number != 0x0f && known->number != 0x0d ? " float" : "");
}

std::string describe(const Texture& texture)
{
    std::string text = std::to_string(texture.width) + " x " + std::to_string(texture.height);
    if (texture.depth > 1)
        text += " x " + std::to_string(texture.depth);
    text += ", " + formatName(texture.format);
    if (texture.layers > 1)
        text += ", " + std::to_string(texture.layers) + " layers";
    return text;
}

bool isBntx(const Bytes& start)
{
    return start.size() >= HeadSize && !std::memcmp(start.data(), "BNTX\0\0\0\0", 8) && getLe<u16>(&start[0x0c]) == 0xfeff;
}

std::vector<Texture> readBntx(const NodePtr& file, u64 at, u64* end)
{
    Checked in(file, at);
    const Bytes head = in.get(0, HeadSize);
    if (!isBntx(head))
        throw Error("There are no textures");
    const u64 size = getLe<u32>(&head[0x1c]);
    const u32 count = getLe<u32>(&head[0x24]);
    if (count > MostTextures)
        throw Error("The textures are damaged");
    const Bytes list = in.get(getLe<u64>(&head[0x28]), count * 8ULL);
    std::vector<Texture> textures;
    for (u32 i = 0; i < count; i++) {
        const Bytes info = in.get(getLe<u64>(&list[i * 8ULL]), 0x78);
        if (std::memcmp(info.data(), "BRTI", 4))
            throw Error("The textures are damaged");
        Texture texture;
        texture.file = file;
        texture.switch2 = !std::memcmp(&head[0x20], "Ounc", 4);
        texture.inOrder = getLe<u16>(&info[0x12]) == 1 || !std::memcmp(&head[0x20], "PC  ", 4);
        texture.format = getLe<u32>(&info[0x1c]);
        texture.width = getLe<u32>(&info[0x24]);
        texture.height = getLe<u32>(&info[0x28]);
        texture.depth = std::max<u32>(getLe<u32>(&info[0x2c]), 1);
        texture.layers = std::max<u32>(getLe<u32>(&info[0x30]), 1);
        texture.blockHeight = getLe<u32>(&info[0x34]) & 7;
        texture.size = getLe<u32>(&info[0x50]);
        std::copy(&info[0x58], &info[0x5c], texture.channels);
        const u64 name = getLe<u64>(&info[0x60]);
        const Bytes text = in.get(name + 2, std::min<u32>(getLe<u16>(in.get(name, 2).data()), 500));
        texture.name.assign(text.begin(), text.end());
        if (texture.name.empty())
            texture.name = "Texture " + std::to_string(i + 1);
        texture.start = at + getLe<u64>(in.get(getLe<u64>(&info[0x70]), 8).data());
        if (!texture.width || !texture.height || texture.depth > MostLayers || texture.layers > MostLayers)
            throw Error("The textures are damaged");
        textures.push_back(std::move(texture));
    }
    if (end)
        *end = at + std::max(size, HeadSize);
    return textures;
}

std::vector<Texture> findTextures(const NodePtr& file, const Job& job)
{
    constexpr std::size_t Step = 0x400000, Overlap = HeadSize;
    std::vector<Texture> all;
    std::set<std::string> names;
    const ReaderPtr reader = file->open();
    Bytes piece;
    for (u64 at = 0, next = 0; at + HeadSize <= file->size(); at += Step) {
        job.check();
        if (next >= at + Step)
            continue; // Inside of the one that was found last.
        piece.resize(std::min<u64>(Step + Overlap, file->size() - at));
        reader->read(at, piece.data(), piece.size());
        for (std::size_t i = next > at ? alignUp(next - at, 8) : 0; i < Step && i + HeadSize <= piece.size(); i += 8) {
            if (std::memcmp(&piece[i], "BNTX\0\0\0\0", 8) || !isBntx(Bytes(piece.begin() + i, piece.begin() + i + HeadSize)))
                continue;
            try {
                for (auto& texture : readBntx(file, at + i, &next)) {
                    const std::string name = texture.name;
                    for (int number = 2; !names.insert(texture.name).second; number++)
                        texture.name = name + " (" + std::to_string(number) + ")";
                    all.push_back(std::move(texture));
                }
            } catch (const Error&) {
                continue; // Only looked like one, or is damaged: others may follow.
            }
            if (next >= at + Step)
                break;
            i = alignUp(next - at, 8) - 8;
        }
    }
    return all;
}

Picture pictureOf(const Texture& texture, u32 index, const Job& job)
{
    const Format* format = formatOf(texture.format);
    if (!format)
        throw Error("YADT does not know the texture's " + formatName(texture.format));
    if (texture.width > LargestSide || texture.height > LargestSide || u64(texture.width) * texture.height > MostPixels)
        throw Error("The texture is too large");
    if (index >= texture.pictures())
        throw Error("The texture does not have so many layers");
    const u32 kind = texture.format & 0xff;
    const Chooser chooser(texture, *format);
    const Bytes in = inOrder(texture, *format, index);
    job.check();
    Picture picture;
    picture.width = texture.width;
    picture.height = texture.height;
    picture.pixels.resize(u64(texture.width) * texture.height * 4);
    if (format->width == 1)
        readPixels(in, *format, kind, chooser, picture);
    else
        readBlocks(in, *format, kind, chooser, picture, job);
    return picture;
}

NodePtr pngOf(const Texture& texture, const Job& job)
{
    if (texture.pictures() == 1)
        return Node::data(texture.name + ".png", pngOf(pictureOf(texture, 0, job)));
    Nodes all;
    for (u32 i = 0; i < texture.pictures(); i++) {
        char number[16];
        std::snprintf(number, sizeof(number), "%03u.png", static_cast<unsigned>(i + 1));
        all.push_back(Node::data(number, pngOf(pictureOf(texture, i, job))));
    }
    return Node::folder(texture.name, std::move(all));
}

} // namespace yadt
