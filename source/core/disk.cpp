// SPDX-License-Identifier: GPL-3.0-or-later
#include "disk.hpp"

#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace yadt {

namespace {
class DiskReader : public Reader {
public:
    explicit DiskReader(const std::string& path) : file_(open(path.c_str(), O_RDONLY))
    {
        if (file_ < 0)
            throw Error("Cannot open " + path + ": " + std::strerror(errno));
    }
    ~DiskReader() override { close(file_); }
    void read(u64 offset, void* data, std::size_t size) override
    {
        if (offset != at_ && lseek(file_, static_cast<off_t>(offset), SEEK_SET) < 0)
            throw Error("Cannot read from the SD card");
        at_ = offset;
        for (u8* p = static_cast<u8*>(data); size;) {
            const ssize_t count = ::read(file_, p, size);
            if (count <= 0) {
                at_ = ~0ULL;
                throw Error("Cannot read from the SD card");
            }
            p += count;
            size -= count;
            at_ += count;
        }
    }
private:
    int file_;
    u64 at_ = 0;
};
} // namespace

NodePtr diskNode(std::string name, const std::string& path)
{
    struct stat info;
    if (stat(path.c_str(), &info))
        return nullptr;
    if (!S_ISDIR(info.st_mode))
        return Node::file(std::move(name), info.st_size, [path] { return std::make_unique<DiskReader>(path); });
    return Node::folder(std::move(name), [path] {
        std::vector<std::string> names;
        DIR* dir = opendir(path.c_str());
        if (!dir)
            throw Error("Cannot open " + path + ": " + std::strerror(errno));
        while (const dirent* entry = readdir(dir))
            if (std::strcmp(entry->d_name, ".") && std::strcmp(entry->d_name, ".."))
                names.push_back(entry->d_name);
        closedir(dir);
        std::sort(names.begin(), names.end());
        Nodes nodes;
        for (const auto& child : names)
            if (auto node = diskNode(child, path + "/" + child))
                nodes.push_back(std::move(node));
        return nodes;
    }, false);
}

} // namespace yadt
