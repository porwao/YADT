// SPDX-License-Identifier: GPL-3.0-or-later
#include "archive.hpp"

#include <algorithm>
#include <cstdio>

namespace yadt {

// Image

void Image::bytes(Bytes data)
{
    if (data.empty())
        return;
    const u64 size = data.size();
    parts_.push_back({ size_, size, std::make_shared<const Bytes>(std::move(data)), nullptr });
    size_ += size;
}

void Image::zeros(u64 count)
{
    if (!count)
        return;
    parts_.push_back({ size_, count, nullptr, nullptr });
    size_ += count;
}

void Image::file(NodePtr node)
{
    if (!node->size())
        return;
    const u64 size = node->size();
    parts_.push_back({ size_, size, nullptr, std::move(node) });
    size_ += size;
}

class ImageReader : public Reader {
public:
    explicit ImageReader(std::shared_ptr<const Image> image) : image_(std::move(image)) {}

    void read(u64 offset, void* data, std::size_t size) override
    {
        if (offset > image_->size_ || size > image_->size_ - offset)
            throw Error("Read past the end");
        u8* out = static_cast<u8*>(data);
        const auto& parts = image_->parts_;
        auto part = std::upper_bound(parts.begin(), parts.end(), offset, [](u64 at, const Image::Part& p) { return at < p.offset; });
        for (--part; size; ++part) {
            const u64 at = offset - part->offset;
            const std::size_t count = std::min<u64>(size, part->size - at);
            if (part->data)
                std::memcpy(out, part->data->data() + at, count);
            else if (part->node) {
                if (open_ != part->node.get()) {
                    reader_.reset();
                    reader_ = part->node->open();
                    open_ = part->node.get();
                }
                reader_->read(at, out, count);
            } else
                std::memset(out, 0, count);
            out += count;
            offset += count;
            size -= count;
        }
    }

private:
    std::shared_ptr<const Image> image_;
    const Node* open_ = nullptr;
    ReaderPtr reader_;
};

NodePtr Image::node(std::string name, std::shared_ptr<const Image> image)
{
    const u64 size = image->size();
    return Node::file(std::move(name), size, [image] { return std::make_unique<ImageReader>(image); });
}

// TAR

namespace {

constexpr u64 BlockSize = 512;

struct TarEntry {
    u64 offset;    ///< Where its headers start.
    NodePtr node;
    s64 parent;    ///< Index of the folder that holds it; -1 at the top.
    u32 headers;   ///< Size of its headers.
};

struct Tar {
    TarProblem problem;
    std::string prefix;
    std::vector<TarEntry> entries;
    u64 size = 0;

    std::string path(std::size_t index) const
    {
        const auto& entry = entries[index];
        std::string own = entry.parent < 0 ? prefix : path(entry.parent) + entry.node->name();
        if (entry.node->isFolder())
            own += "/";
        return own;
    }
};

void putOctal(u8* field, int digits, u64 value)
{
    for (int i = digits - 1; i >= 0; i--, value >>= 3)
        field[i] = '0' + (value & 7);
}

/// One header block in the ustar format.
void appendHeader(Bytes& out, const std::string& path, char type, u64 size)
{
    u8 header[BlockSize] = {};
    std::memcpy(header, path.data(), std::min<std::size_t>(path.size(), 100));
    putOctal(header + 100, 7, type == '5' ? 0755 : 0644);
    putOctal(header + 108, 7, 0);
    putOctal(header + 116, 7, 0);
    if (size < 1ULL << 33)
        putOctal(header + 124, 11, size);
    else { // The extension that every current tool reads: a binary number, marked by the top bit.
        header[124] = 0x80;
        for (int i = 0; i < 8; i++)
            header[135 - i] = static_cast<u8>(size >> (8 * i));
    }
    putOctal(header + 136, 11, 0);
    std::memset(header + 148, ' ', 8);
    header[156] = type;
    std::memcpy(header + 257, "ustar\00000", 8);
    u32 sum = 0;
    for (const u8 byte : header)
        sum += byte;
    putOctal(header + 148, 6, sum);
    header[154] = 0;
    out.insert(out.end(), header, header + BlockSize);
}

bool needsPax(const std::string& path)
{
    return path.size() > 100 || std::any_of(path.begin(), path.end(), [](char c) { return static_cast<u8>(c) >= 0x80; });
}

std::string paxRecord(const std::string& path)
{
    const std::string rest = " path=" + path + "\n";
    std::size_t length = rest.size() + 1;
    while (std::to_string(length).size() + rest.size() != length)
        length = std::to_string(length).size() + rest.size();
    return std::to_string(length) + rest;
}

u32 headersSize(const std::string& path)
{
    return needsPax(path) ? BlockSize * 2 + alignUp(paxRecord(path).size(), BlockSize) : BlockSize;
}

Bytes headersOf(const std::string& path, const Node& node)
{
    Bytes out;
    if (needsPax(path)) {
        const std::string record = paxRecord(path);
        appendHeader(out, "PaxHeaders/path", 'x', record.size());
        out.insert(out.end(), record.begin(), record.end());
        out.resize(alignUp(out.size(), BlockSize));
    }
    appendHeader(out, path, node.isFolder() ? '5' : '0', node.size());
    return out;
}

void addToTar(Tar& tar, const NodePtr& node, s64 parent, const std::string& folder, const std::atomic<bool>* cancel)
{
    if (cancel && *cancel)
        throw Cancelled();
    const std::string path = (parent < 0 ? tar.prefix : folder + node->name()) + (node->isFolder() ? "/" : "");
    const u32 headers = headersSize(path);
    tar.entries.push_back({ tar.size, node, parent, headers });
    tar.size += headers + alignUp(node->size(), BlockSize);
    if (!node->isFolder())
        return;
    const s64 index = tar.entries.size() - 1;
    Nodes children;
    try {
        children = node->children();
    } catch (const Cancelled&) {
        throw;
    } catch (const Error& error) {
        if (!tar.problem)
            throw;
        tar.problem(path + ": " + error.what());
    }
    for (const auto& child : children)
        addToTar(tar, child, index, path, cancel);
}

class TarReader : public Reader {
public:
    explicit TarReader(std::shared_ptr<const Tar> tar) : tar_(std::move(tar)) {}

    void read(u64 offset, void* data, std::size_t size) override
    {
        if (offset > tar_->size || size > tar_->size - offset)
            throw Error("Read past the end");
        u8* out = static_cast<u8*>(data);
        const auto& entries = tar_->entries;
        std::size_t index = std::upper_bound(entries.begin(), entries.end(), offset,
            [](u64 at, const TarEntry& e) { return at < e.offset; }) - entries.begin();
        for (index--; size; index++) {
            const auto& entry = entries[index];
            const u64 end = index + 1 < entries.size() ? entries[index + 1].offset : tar_->size;
            while (size && offset < end) {
                const u64 at = offset - entry.offset;
                std::size_t count;
                if (at < entry.headers) {
                    if (index != headersIndex_) {
                        headers_ = headersOf(tar_->path(index), *entry.node);
                        headersIndex_ = index;
                    }
                    count = std::min<u64>(size, entry.headers - at);
                    std::memcpy(out, headers_.data() + at, count);
                } else if (at - entry.headers < entry.node->size()) {
                    const u64 inFile = at - entry.headers;
                    count = std::min<u64>(size, entry.node->size() - inFile);
                    readFile(index, inFile, out, count);
                } else {
                    count = std::min<u64>(size, end - offset);
                    std::memset(out, 0, count);
                }
                out += count;
                offset += count;
                size -= count;
            }
        }
    }

private:
    void readFile(std::size_t index, u64 offset, u8* out, std::size_t size)
    {
        const Node* node = tar_->entries[index].node.get();
        if (failed_ == node) {
            std::memset(out, 0, size);
            return;
        }
        try {
            if (open_ != node) {
                open_ = nullptr;
                reader_.reset();
                reader_ = node->open();
                open_ = node;
            }
            reader_->read(offset, out, size);
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) {
            if (!tar_->problem)
                throw;
            tar_->problem(tar_->path(index) + ": " + error.what());
            failed_ = node;
            std::memset(out, 0, size);
        }
    }

    std::shared_ptr<const Tar> tar_;
    Bytes headers_;
    std::size_t headersIndex_ = ~std::size_t(0);
    const Node* open_ = nullptr;
    const Node* failed_ = nullptr;
    ReaderPtr reader_;
};

} // namespace

NodePtr tarOf(std::string name, const NodePtr& folder, const std::string& prefix, const std::atomic<bool>* cancel, TarProblem problem)
{
    const auto tar = std::make_shared<Tar>();
    tar->prefix = prefix;
    tar->problem = std::move(problem);
    addToTar(*tar, folder, -1, "", cancel);
    tar->size += BlockSize * 2; // Marks the end.
    const std::shared_ptr<const Tar> done = tar;
    return Node::file(std::move(name), done->size, [done] { return std::make_unique<TarReader>(done); });
}

// NSP (PFS0)

NodePtr nspOf(std::string name, const Nodes& files)
{
    Bytes names;
    Bytes entries;
    u64 offset = 0;
    for (const auto& file : files) {
        appendLe<u64>(entries, offset);
        appendLe<u64>(entries, file->size());
        appendLe<u32>(entries, names.size());
        appendLe<u32>(entries, 0);
        names.insert(names.end(), file->name().begin(), file->name().end());
        names.push_back(0);
        offset += file->size();
    }
    names.resize(alignUp(0x10 + entries.size() + names.size(), 0x20) - 0x10 - entries.size());
    Bytes header = { 'P', 'F', 'S', '0' };
    appendLe<u32>(header, files.size());
    appendLe<u32>(header, names.size());
    appendLe<u32>(header, 0);
    header.insert(header.end(), entries.begin(), entries.end());
    header.insert(header.end(), names.begin(), names.end());
    const auto image = std::make_shared<Image>();
    image->bytes(std::move(header));
    for (const auto& file : files)
        image->file(file);
    return Image::node(std::move(name), image);
}

Nodes openPfs0(const NodePtr& file)
{
    const auto shared = std::make_shared<SharedReader>(file->open());
    u8 head[0x10];
    if (file->size() < sizeof(head))
        throw Error("This is not an NSP");
    shared->read(0, head, sizeof(head));
    const u32 count = getLe<u32>(head + 4), namesSize = getLe<u32>(head + 8);
    if (std::memcmp(head, "PFS0", 4) || count > 0x4000 || namesSize > 0x400000)
        throw Error("This is not an NSP");
    const u64 start = 0x10 + count * 0x18ULL + namesSize;
    if (start > file->size())
        throw Error("This NSP is cut off");
    Bytes table(start - 0x10);
    if (!table.empty())
        shared->read(0x10, table.data(), table.size());
    Nodes nodes;
    for (u32 i = 0; i < count; i++) {
        const u8* entry = table.data() + i * 0x18;
        const u64 offset = getLe<u64>(entry), size = getLe<u64>(entry + 8);
        const u32 at = getLe<u32>(entry + 16);
        if (at >= namesSize || offset > file->size() - start || size > file->size() - start - offset)
            throw Error("This NSP is damaged or cut off");
        const char* text = reinterpret_cast<const char*>(table.data() + count * 0x18ULL + at);
        nodes.push_back(Node::file(std::string(text, strnlen(text, namesSize - at)), size,
            [shared, offset, size, start] { return partOf(shared, start + offset, size); }));
    }
    return nodes;
}

// RomFS

namespace {

constexpr u32 NoEntry = 0xffffffff;

struct Romfs {
    std::shared_ptr<SharedReader> data;
    u64 imageSize = 0, fileData = 0;
    Bytes folders, files;

    std::string name(const Bytes& table, u64 at, u32 fixed, u32 length) const
    {
        if (at + fixed + length > table.size() || length > 0x1000)
            throw Error("The RomFS is damaged");
        return std::string(reinterpret_cast<const char*>(table.data()) + at + fixed, length);
    }
};

/// The files and folders in the folder at `at` in the table.
Nodes romfsFolder(const std::shared_ptr<const Romfs>& romfs, u32 at)
{
    const auto check = [](const Bytes& table, u64 at, u32 fixed) {
        if (at + fixed > table.size())
            throw Error("The RomFS is damaged");
    };
    check(romfs->folders, at, 0x18);
    const u32 firstFolder = getLe<u32>(&romfs->folders[at + 8]), firstFile = getLe<u32>(&romfs->folders[at + 12]);
    Nodes nodes;
    u64 left = romfs->folders.size() / 0x18 + romfs->files.size() / 0x20 + 2; // Against loops.
    for (u32 next = firstFolder; next != NoEntry;) {
        check(romfs->folders, next, 0x18);
        const u8* entry = &romfs->folders[next];
        const u32 folder = next;
        nodes.push_back(Node::folder(romfs->name(romfs->folders, next, 0x18, getLe<u32>(entry + 0x14)),
            [romfs, folder] { return romfsFolder(romfs, folder); }, false));
        next = getLe<u32>(entry + 4);
        if (!--left)
            throw Error("The RomFS is damaged");
    }
    for (u32 next = firstFile; next != NoEntry;) {
        check(romfs->files, next, 0x20);
        const u8* entry = &romfs->files[next];
        const u64 offset = getLe<u64>(entry + 8), size = getLe<u64>(entry + 16);
        const u64 start = romfs->fileData + offset;
        if (offset > romfs->imageSize || start > romfs->imageSize || size > romfs->imageSize - start)
            throw Error("The RomFS is damaged");
        nodes.push_back(Node::file(romfs->name(romfs->files, next, 0x20, getLe<u32>(entry + 0x1c)), size,
            [romfs, start, size] { return partOf(romfs->data, start, size); }));
        next = getLe<u32>(entry + 4);
        if (!--left)
            throw Error("The RomFS is damaged");
    }
    return nodes;
}

} // namespace

Nodes openRomfs(const NodePtr& image)
{
    const auto romfs = std::make_shared<Romfs>();
    romfs->data = std::make_shared<SharedReader>(image->open());
    romfs->imageSize = image->size();
    u8 header[0x50];
    if (image->size() < sizeof(header))
        throw Error("The RomFS is too small");
    romfs->data->read(0, header, sizeof(header));
    const auto field = [&header](int index) { return getLe<u64>(header + 8 * index); };
    if (field(0) != sizeof(header))
        throw Error("The RomFS has an unknown format");
    const auto table = [&](int index) {
        const u64 offset = field(index), size = field(index + 1);
        if (offset > image->size() || size > image->size() - offset || size > 0x10000000)
            throw Error("The RomFS is damaged");
        Bytes data(size);
        if (size)
            romfs->data->read(offset, data.data(), size);
        return data;
    };
    romfs->folders = table(3);
    romfs->files = table(7);
    romfs->fileData = field(9);
    return romfsFolder(romfs, 0);
}

bool isRomfs(const NodePtr& image)
{
    u8 header[0x50];
    if (image->size() < sizeof(header))
        return false;
    image->open()->read(0, header, sizeof(header));
    if (getLe<u64>(header) != sizeof(header))
        return false;
    for (int i = 1; i < 9; i += 2) {
        const u64 offset = getLe<u64>(header + 8 * i), size = getLe<u64>(header + 8 * (i + 1));
        if (offset > image->size() || size > image->size() - offset)
            return false;
    }
    return getLe<u64>(header + 72) <= image->size();
}

} // namespace yadt
