// SPDX-License-Identifier: GPL-3.0-or-later
#include "readers.hpp"

#include <algorithm>

namespace yadt::console {

constexpr int Tries = 3;
constexpr s64 Pause = 20000000; // 20 ms

void check(Result result, const std::string& what)
{
    if (R_SUCCEEDED(result))
        return;
    const std::string hint = resultHint(result);
    throw Error(what + ": " + resultText(result) + (hint.empty() ? "" : ", " + hint), result);
}

/// Now and then a read fails once, above all from cartridges.
template <typename F>
static Result again(F run)
{
    Result result = 0;
    for (int i = 0; i < Tries; i++) {
        result = run();
        if (R_SUCCEEDED(result))
            return result;
        svcSleepThread(Pause);
    }
    return result;
}

void StorageReader::read(u64 offset, void* data, std::size_t size)
{
    check(again([&] { return fsStorageRead(&storage_, offset, data, size); }), "Cannot read");
}

namespace {

/// Closes the file system when nobody needs it any more.
struct FileSystem {
    explicit FileSystem(FsFileSystem fs) : fs(fs) {}
    ~FileSystem() { fsFsClose(&fs); }
    FileSystem(const FileSystem&) = delete;
    FileSystem& operator=(const FileSystem&) = delete;
    FsFileSystem fs;
};
using FileSystemPtr = std::shared_ptr<FileSystem>;

/// The system takes a path in a buffer of this size only.
struct Path {
    char text[FS_MAX_PATH] = {};
    explicit Path(const std::string& path)
    {
        if (path.size() >= sizeof(text))
            throw Error("The path is too long: " + path);
        std::memcpy(text, path.data(), path.size());
    }
};

class FileReader : public Reader {
public:
    FileReader(FileSystemPtr fs, const std::string& path) : fs_(std::move(fs))
    {
        const Path name(path);
        check(again([&] { return fsFsOpenFile(&fs_->fs, name.text, FsOpenMode_Read, &file_); }), "Cannot open " + path);
    }
    ~FileReader() override { fsFileClose(&file_); }
    void read(u64 offset, void* data, std::size_t size) override
    {
        for (u8* p = static_cast<u8*>(data); size;) {
            u64 count = 0;
            check(again([&] { return fsFileRead(&file_, offset, p, size, FsReadOption_None, &count); }), "Cannot read");
            if (!count)
                throw Error("The file is shorter than expected");
            p += count;
            offset += count;
            size -= count;
        }
    }
private:
    FileSystemPtr fs_;
    FsFile file_ = {};
};

Nodes list(const FileSystemPtr& fs, const std::string& path)
{
    const Path name(path.empty() ? "/" : path);
    FsDir dir;
    check(fsFsOpenDirectory(&fs->fs, name.text, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir), "Cannot open " + path + "/");
    Nodes nodes;
    std::vector<FsDirectoryEntry> entries(32);
    Result result;
    while (true) {
        s64 count = 0;
        result = fsDirRead(&dir, &count, entries.size(), entries.data());
        if (R_FAILED(result) || count <= 0)
            break;
        for (s64 i = 0; i < count; i++) {
            const std::string child = entries[i].name, whole = path + "/" + child;
            if (entries[i].type == FsDirEntryType_Dir)
                nodes.push_back(Node::folder(child, [fs, whole] { return list(fs, whole); }, false));
            else
                nodes.push_back(Node::file(child, entries[i].file_size, [fs, whole] { return std::make_unique<FileReader>(fs, whole); }));
        }
    }
    fsDirClose(&dir);
    check(result, "Cannot list " + path + "/");
    std::sort(nodes.begin(), nodes.end(), [](const NodePtr& a, const NodePtr& b) { return a->name() < b->name(); });
    return nodes;
}

} // namespace

NodePtr fileSystemNode(std::string name, OpenFileSystem open)
{
    return Node::folder(std::move(name), [open] { return list(std::make_shared<FileSystem>(open()), ""); }, false);
}

} // namespace yadt::console
