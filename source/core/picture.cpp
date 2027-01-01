// SPDX-License-Identifier: GPL-3.0-or-later
#include "picture.hpp"

#include <memory>
#include <zlib.h>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_MAX_DIMENSIONS 16384
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "../../lib/pictures/stb_image.h"
#pragma GCC diagnostic pop

namespace yadt {

static_assert(STBI_MAX_DIMENSIONS == LargestSide);

bool isPicture(const Bytes& start)
{
    const auto is = [&start](const char* text, std::size_t size) { return start.size() >= 16 && !std::memcmp(start.data(), text, size); };
    return is("\x89PNG\r\n\x1a\n", 8) || is("\xff\xd8\xff", 3) || is("GIF8", 4) || (is("BM", 2) && !getLe<u32>(&start[6]));
}

Picture readPicture(const Bytes& file)
{
    int width = 0, height = 0, kinds = 0;
    if (file.size() > 0x40000000 || !stbi_info_from_memory(file.data(), static_cast<int>(file.size()), &width, &height, &kinds) || width < 1 || height < 1)
        throw Error("The picture cannot be read");
    if (static_cast<u64>(width) * height > MostPixels)
        throw Error("The picture is too large");
    const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &width, &height, &kinds, 4), stbi_image_free);
    if (!pixels)
        throw Error("The picture is damaged");
    Picture picture;
    picture.width = width;
    picture.height = height;
    picture.pixels.assign(pixels.get(), pixels.get() + static_cast<std::size_t>(width) * height * 4);
    return picture;
}

Bytes pngOf(const Picture& picture)
{
    const std::size_t row = picture.width * 4ULL;
    Bytes out = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    const auto number = [&out](u32 value) {
        for (int shift = 24; shift >= 0; shift -= 8)
            out.push_back(static_cast<u8>(value >> shift));
    };
    const auto chunk = [&](const char* name, const Bytes& data) {
        number(data.size());
        const std::size_t from = out.size();
        out.insert(out.end(), name, name + 4);
        out.insert(out.end(), data.begin(), data.end());
        number(crc32(0, &out[from], out.size() - from));
    };
    Bytes head(13);
    for (int i = 0; i < 4; i++) {
        head[i] = static_cast<u8>(picture.width >> (24 - 8 * i));
        head[4 + i] = static_cast<u8>(picture.height >> (24 - 8 * i));
    }
    head[8] = 8; // Bits
    head[9] = 6; // Red, green, blue and alpha
    chunk("IHDR", head);

    // Each byte as the difference to the one above, which packs better. In pieces, as a picture can be
    // larger than what zlib takes at once on the console.
    z_stream stream = {};
    if (deflateInit(&stream, 6) != Z_OK)
        throw Error("Out of memory");
    const std::unique_ptr<z_stream, int (*)(z_stream*)> cleaner(&stream, deflateEnd);
    Bytes line(row + 1), piece(0x40000);
    line[0] = 2;
    stream.next_out = piece.data();
    stream.avail_out = piece.size();
    const auto put = [&] {
        chunk("IDAT", Bytes(piece.begin(), piece.end() - stream.avail_out));
        stream.next_out = piece.data();
        stream.avail_out = piece.size();
    };
    for (u32 y = 0; y <= picture.height; y++) {
        const bool last = y == picture.height;
        for (std::size_t x = 0; !last && x < row; x++)
            line[x + 1] = static_cast<u8>(picture.pixels[y * row + x] - (y ? picture.pixels[(y - 1) * row + x] : 0));
        stream.next_in = line.data();
        stream.avail_in = last ? 0 : line.size();
        for (;;) {
            const int result = deflate(&stream, last ? Z_FINISH : Z_NO_FLUSH);
            if (!stream.avail_out)
                put();
            else if (last ? result == Z_STREAM_END : !stream.avail_in)
                break;
            else if (result < 0)
                throw Error("The picture cannot be packed");
        }
    }
    if (stream.avail_out != piece.size())
        put();
    chunk("IEND", {});
    return out;
}

} // namespace yadt
