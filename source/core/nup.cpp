// SPDX-License-Identifier: GPL-3.0-or-later
//
// Written from the specification of version 1: https://github.com/a55uka/nup
#include "nup.hpp"

#include "nacp.hpp"

#include <algorithm>
#include <map>
#include <tuple>
#include <unordered_map>
#include <zstd.h>

namespace yadt {

const char* const NupWarning =
    "Not recommended. NUP is a file format made with the help of AI that is mostly used by pirates. It "
    "compresses badly: most game data is compressed already, so a NUP often saves next to no space. The "
    "option is only here for completeness. Choose folders or TAR to keep your games.";

namespace {

constexpr u32 None = 0xffffffff;
constexpr u64 HeaderSize = 0x80, TocHeaderSize = 0x30, PackageSize = 0x40, FolderSize = 0x18, FileSize = 0x50;

struct Folder {
    u32 name = 0, nameSize = 0;
    std::vector<u32> children; ///< Folders by index; files by index with the top bit set.
};

struct File {
    u32 name = 0, nameSize = 0;
    NodePtr node;
    u64 offset = 0, stored = 0;
    Hash hash {};
    u8 codec = 0;
};

constexpr u32 IsFile = 0x80000000;

/// The table of contents while it is being made.
class Contents {
public:
    Contents(const std::vector<NupPackage>& packages, const std::string& language, Job& job)
        : packages_(packages), language_(language), job_(job)
    {
        for (const auto& package : packages_) {
            Roots root;
            root.root = addFolder("");
            // First the tree, then the reference to its parent: adding folders moves them in memory.
            if (package.exefs) {
                root.exefs = addTree(package.exefs, "exefs");
                folders[root.root].children.push_back(root.exefs);
            }
            if (package.romfs) {
                root.romfs = addTree(package.romfs, "romfs");
                folders[root.root].children.push_back(root.romfs);
            }
            roots_.push_back(root);
        }
        for (const auto& file : files)
            job_.total += file.node->size();
        job_.filesTotal = files.size();
        slots_ = 0;
        for (const auto& folder : folders)
            slots_ += folder.children.size();
        poolOffset_ = TocHeaderSize + packages_.size() * PackageSize + folders.size() * FolderSize + files.size() * FileSize + slots_ * 4;
        size = poolOffset_ + pool_.size();
        blobs = alignUp(HeaderSize + size, 16);
    }

    /// The start of the file: header and table. `metas`: where the package descriptions are.
    Bytes finish(const std::vector<std::pair<u64, u32>>& metas, u64 fileSize) const
    {
        Bytes toc = { 'T', 'O', 'C', 1 };
        toc.reserve(size);
        appendLe<u32>(toc, packages_.size());
        appendLe<u64>(toc, folders.size());
        appendLe<u64>(toc, files.size());
        appendLe<u64>(toc, poolOffset_);
        appendLe<u64>(toc, pool_.size());
        appendLe<u64>(toc, 0);
        const bool hasBase = std::any_of(packages_.begin(), packages_.end(), [](const auto& p) { return p.kind == NupPackage::Base; });
        for (std::size_t i = 0; i < packages_.size(); i++) {
            appendLe<u64>(toc, packages_[i].id);
            appendLe<u32>(toc, roots_[i].root);
            appendLe<u32>(toc, roots_[i].exefs);
            appendLe<u32>(toc, roots_[i].romfs);
            appendLe<u32>(toc, packages_[i].version);
            toc.push_back(packages_[i].kind);
            toc.push_back(packages_[i].kind == NupPackage::Update && !hasBase ? 1 : 0);
            appendLe<u16>(toc, 0);
            appendLe<u32>(toc, 0);
            appendLe<u64>(toc, metas[i].first);
            appendLe<u32>(toc, metas[i].second);
            toc.resize(toc.size() + 20);
        }
        u32 slot = 0;
        for (const auto& folder : folders) {
            appendLe<u32>(toc, folder.name);
            appendLe<u32>(toc, folder.nameSize);
            appendLe<u32>(toc, slot);
            appendLe<u32>(toc, folder.children.size());
            appendLe<u64>(toc, 0);
            slot += folder.children.size();
        }
        for (const auto& file : files) {
            appendLe<u32>(toc, file.name);
            appendLe<u32>(toc, file.nameSize);
            appendLe<u64>(toc, file.node->size());
            // Strict readers refuse empty files with a place (KaiDump issue 12).
            appendLe<u64>(toc, file.node->size() ? file.offset : 0);
            appendLe<u64>(toc, file.stored);
            toc.insert(toc.end(), file.hash.begin(), file.hash.end());
            toc.push_back(file.codec);
            toc.resize(toc.size() + 15);
        }
        for (const auto& folder : folders)
            for (const u32 child : folder.children)
                appendLe<u32>(toc, child & IsFile ? (child & ~IsFile) + folders.size() : child);
        toc.insert(toc.end(), pool_.begin(), pool_.end());

        Bytes ids;
        for (const auto& package : packages_) {
            appendLe<u64>(ids, package.id);
            appendLe<u32>(ids, package.version);
            ids.push_back(package.kind);
        }
        const Hash uuid = Sha256::of(ids.data(), ids.size()), hash = Sha256::of(toc.data(), toc.size());
        Bytes out = { 'N', 'U', 'P', 1 };
        out.reserve(blobs);
        appendLe<u16>(out, HeaderSize);
        appendLe<u16>(out, 1);
        appendLe<u64>(out, HeaderSize);
        appendLe<u64>(out, toc.size());
        out.insert(out.end(), hash.begin(), hash.end());
        appendLe<u64>(out, blobs);
        appendLe<u64>(out, fileSize);
        appendLe<u32>(out, packages_.size());
        appendLe<u32>(out, 0);
        out.insert(out.end(), uuid.begin(), uuid.begin() + 16);
        out.resize(HeaderSize);
        out.insert(out.end(), toc.begin(), toc.end());
        out.resize(blobs);
        return out;
    }

    /// The description of a package: names, icons and program data.
    Bytes meta(std::size_t index) const
    {
        const auto& package = packages_[index];
        Bytes out;
        const auto add = [&out](u16 type, const Bytes& data) {
            if (data.empty())
                return;
            appendLe<u16>(out, type);
            appendLe<u16>(out, 0);
            appendLe<u32>(out, data.size());
            out.insert(out.end(), data.begin(), data.end());
        };
        const auto text = [](const std::string& value) { return Bytes(value.begin(), value.end()); };
        if (package.exefs) {
            if (const auto npdm = childOf(package.exefs, "main.npdm"))
                add(1, npdm->readAll());
            if (const auto main = childOf(package.exefs, "main"); main && main->size() >= 0x60) {
                Bytes id(0x20);
                main->open()->read(0x40, id.data(), id.size());
                add(7, id);
            }
        }
        add(2, package.nacp);
        const Nacp nacp = parseNacp(package.nacp);
        const auto* name = nacp.best(language_);
        const Bytes* icon = package.icons.empty() ? nullptr : &package.icons.front().second;
        for (const auto& [language, data] : package.icons)
            if (name && language == name->language)
                icon = &data;
        if (icon)
            add(3, *icon);
        add(4, text(nacp.displayVersion));
        add(5, text(name ? name->name : package.name));
        add(6, text(name ? name->publisher : ""));
        add(8, text("YADT"));
        const auto record = [](Bytes& to, const std::string& language, const auto& data) {
            to.push_back(static_cast<u8>(language.size()));
            to.insert(to.end(), language.begin(), language.end());
            appendLe<u32>(to, data.size());
            to.insert(to.end(), data.begin(), data.end());
        };
        Bytes names, icons;
        for (const auto& entry : nacp.names)
            if (!entry.language.empty())
                record(names, entry.language, entry.name);
        for (const auto& [language, data] : package.icons)
            if (!language.empty())
                record(icons, language, data);
        add(9, names);
        add(10, icons);
        return out;
    }

    std::vector<Folder> folders;
    std::vector<File> files;
    u64 size = 0, blobs = 0;

private:
    struct Roots {
        u32 root = None, exefs = None, romfs = None;
    };

    std::pair<u32, u32> addName(const std::string& name)
    {
        const auto [entry, added] = names_.emplace(name, pool_.size());
        if (added)
            pool_.insert(pool_.end(), name.begin(), name.end());
        return { entry->second, static_cast<u32>(name.size()) };
    }

    u32 addFolder(const std::string& name)
    {
        Folder folder;
        std::tie(folder.name, folder.nameSize) = addName(name);
        folders.push_back(std::move(folder));
        return folders.size() - 1;
    }

    u32 addTree(const NodePtr& node, const std::string& name)
    {
        job_.check();
        const u32 index = addFolder(name);
        Nodes children = node->children();
        std::sort(children.begin(), children.end(), [](const NodePtr& a, const NodePtr& b) { return a->name() < b->name(); });
        std::vector<u32> list;
        for (const auto& child : children) {
            if (child->isFolder()) {
                list.push_back(addTree(child, child->name()));
                continue;
            }
            File file;
            std::tie(file.name, file.nameSize) = addName(child->name());
            file.node = child;
            list.push_back(files.size() | IsFile);
            files.push_back(std::move(file));
        }
        folders[index].children = std::move(list);
        return index;
    }

    const std::vector<NupPackage>& packages_;
    std::string language_;
    Job& job_;
    std::vector<Roots> roots_;
    std::unordered_map<std::string, u32> names_;
    Bytes pool_;
    u64 slots_ = 0, poolOffset_ = 0;
};

/// Files with the same content are stored once.
class Known {
public:
    const File* find(const std::vector<File>& files, const File& file)
    {
        const auto found = byHash_.find(file.hash);
        return found == byHash_.end() ? nullptr : &files[found->second];
    }
    void add(const File& file, std::size_t index) { byHash_.emplace(file.hash, index); }
private:
    std::map<Hash, std::size_t> byHash_;
};

} // namespace

NodePtr nupOf(std::string name, const std::vector<NupPackage>& packages, const std::string& language, Job& job)
{
    Contents contents(packages, language, job);
    Known known;
    u64 end = contents.blobs;
    const auto image = std::make_shared<Image>();
    std::vector<NodePtr> parts;
    for (std::size_t i = 0; i < contents.files.size(); i++) {
        auto& file = contents.files[i];
        job.say(file.node->name());
        Sha256 sha;
        const auto reader = file.node->open();
        stream(*reader, file.node->size(), job, [&](const u8* data, std::size_t size) {
            sha.update(data, size);
            job.done += size;
        });
        job.filesDone++;
        file.hash = sha.finish();
        file.stored = file.node->size();
        if (!file.stored)
            continue;
        if (const File* same = known.find(contents.files, file)) {
            file.offset = same->offset;
            continue;
        }
        known.add(file, i);
        file.offset = end;
        end = alignUp(end + file.stored, 16);
        parts.push_back(file.node);
    }
    std::vector<std::pair<u64, u32>> metas;
    std::vector<Bytes> blocks;
    for (std::size_t i = 0; i < packages.size(); i++) {
        blocks.push_back(contents.meta(i));
        metas.emplace_back(end, blocks.back().size());
        end = alignUp(end + blocks.back().size(), 16);
    }
    image->bytes(contents.finish(metas, end));
    for (const auto& part : parts) {
        image->file(part);
        image->zeros(alignUp(image->size(), 16) - image->size());
    }
    for (auto& block : blocks) {
        image->bytes(std::move(block));
        image->zeros(alignUp(image->size(), 16) - image->size());
    }
    return Image::node(std::move(name), image);
}

void writeNup(OutputFile& out, const std::vector<NupPackage>& packages, const std::string& language, Job& job)
{
    Contents contents(packages, language, job);
    Known known;
    const std::unique_ptr<ZSTD_CCtx, std::size_t (*)(ZSTD_CCtx*)> zstd(ZSTD_createCCtx(), ZSTD_freeCCtx);
    if (!zstd)
        throw Error("Out of memory");
    Bytes packed(ZSTD_CStreamOutSize());
    // Everything after the table comes first; the table needs the hashes and sizes.
    u64 end = contents.blobs;
    const u8 zeros[16] = {};
    const auto pad = [&] {
        const u64 to = alignUp(end, 16);
        if (to != end)
            out.write(end, zeros, to - end);
        end = to;
    };
    for (std::size_t i = 0; i < contents.files.size(); i++) {
        auto& file = contents.files[i];
        const u64 size = file.node->size();
        job.say(file.node->name());
        Sha256 sha;
        u64 stored = 0;
        bool fits = size > 0;
        ZSTD_CCtx_reset(zstd.get(), ZSTD_reset_session_and_parameters);
        ZSTD_CCtx_setParameter(zstd.get(), ZSTD_c_compressionLevel, 3);
        ZSTD_CCtx_setPledgedSrcSize(zstd.get(), size);
        const auto reader = file.node->open();
        stream(*reader, size, job, [&](const u8* data, std::size_t count) {
            sha.update(data, count);
            job.done += count;
            ZSTD_inBuffer in = { data, count, 0 };
            while (fits && in.pos < in.size) {
                ZSTD_outBuffer to = { packed.data(), packed.size(), 0 };
                if (ZSTD_isError(ZSTD_compressStream2(zstd.get(), &to, &in, ZSTD_e_continue)) || stored + to.pos >= size) {
                    fits = false;
                    break;
                }
                if (to.pos)
                    out.write(end + stored, packed.data(), to.pos);
                stored += to.pos;
            }
        });
        for (bool more = fits; more;) {
            ZSTD_inBuffer in = { nullptr, 0, 0 };
            ZSTD_outBuffer to = { packed.data(), packed.size(), 0 };
            const std::size_t left = ZSTD_compressStream2(zstd.get(), &to, &in, ZSTD_e_end);
            if (ZSTD_isError(left) || stored + to.pos >= size) {
                fits = false;
                break;
            }
            if (to.pos)
                out.write(end + stored, packed.data(), to.pos);
            stored += to.pos;
            more = left != 0;
        }
        job.filesDone++;
        file.hash = sha.finish();
        if (!size)
            continue;
        if (const File* same = known.find(contents.files, file)) {
            file.offset = same->offset;
            file.stored = same->stored;
            file.codec = same->codec;
            continue; // What was written for it gets overwritten by the next one.
        }
        if (!fits) { // Not smaller: store it as it is.
            u64 at = 0;
            const auto again = file.node->open();
            stream(*again, size, job, [&](const u8* data, std::size_t count) {
                out.write(end + at, data, count);
                at += count;
            });
            stored = size;
        }
        known.add(file, i);
        file.offset = end;
        file.stored = stored;
        file.codec = fits ? 1 : 0;
        end += stored;
        pad();
    }
    std::vector<std::pair<u64, u32>> metas;
    for (std::size_t i = 0; i < packages.size(); i++) {
        const Bytes block = contents.meta(i);
        metas.emplace_back(end, block.size());
        if (!block.empty())
            out.write(end, block.data(), block.size());
        end += block.size();
        pad();
    }
    const Bytes start = contents.finish(metas, end);
    out.write(0, start.data(), start.size());
    out.finish(end);
}

} // namespace yadt
