// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

#include <functional>
#include <memory>
#include <mutex>

namespace yadt {

/// Reads a file at any place. Only one thread at a time may use a Reader.
class Reader {
public:
    virtual ~Reader() = default;
    /// Reads exactly `size` bytes, or throws an Error.
    virtual void read(u64 offset, void* data, std::size_t size) = 0;
};
using ReaderPtr = std::unique_ptr<Reader>;

class Node;
using NodePtr = std::shared_ptr<const Node>;
using Nodes = std::vector<NodePtr>;

/// A file or folder that YADT can hand out: to the SD card, over USB or over the network.
///
/// Nothing is read before it is needed. A folder is listed when somebody looks into it, and a
/// file opened when somebody reads it, so the whole console fits in one tree.
class Node {
public:
    using Open = std::function<ReaderPtr()>;
    using List = std::function<Nodes()>;

    static NodePtr file(std::string name, u64 size, Open open);
    static NodePtr data(std::string name, Bytes content);
    static NodePtr text(std::string name, const std::string& content);
    static NodePtr folder(std::string name, Nodes children);
    /// `keep`: list it once only. Otherwise again each time, to save memory for large folders or
    /// to see changes.
    static NodePtr folder(std::string name, List list, bool keep = true);
    /// The same file or folder by another name.
    static NodePtr renamed(const NodePtr& node, std::string name);

    const std::string& name() const { return name_; }
    bool isFolder() const { return folder_; }
    u64 size() const { return size_; }
    /// What a folder holds. Throws an Error when it cannot be read.
    Nodes children() const;
    ReaderPtr open() const;
    /// The whole content of a small file.
    Bytes readAll(u64 limit = 0x1000000) const;

private:
    Node() = default;
    std::string name_;
    bool folder_ = false, keep_ = true;
    u64 size_ = 0;
    Open open_;
    List list_;
    mutable std::mutex mutex_;
    mutable bool listed_ = false;
    mutable Nodes children_;
};

/// Reads from memory.
class MemoryReader : public Reader {
public:
    explicit MemoryReader(std::shared_ptr<const Bytes> data) : data_(std::move(data)) {}
    void read(u64 offset, void* data, std::size_t size) override;
private:
    std::shared_ptr<const Bytes> data_;
};

/// A part of something that can be read by several threads, such as a file in a RomFS.
class SharedReader {
public:
    explicit SharedReader(ReaderPtr reader) : reader_(std::move(reader)) {}
    void read(u64 offset, void* data, std::size_t size);
private:
    std::mutex mutex_;
    ReaderPtr reader_;
};
ReaderPtr partOf(std::shared_ptr<SharedReader> whole, u64 offset, u64 size);

/// The node at `path` ("a/b/c") below `root`; null when there is none.
NodePtr find(const NodePtr& root, const std::string& path);
/// The child with this name; null when there is none.
NodePtr childOf(const NodePtr& folder, const std::string& name);

/// The same tree for something that keeps all of its nodes, such as a TAR. Its nodes know only their
/// path, and it lists the real folders again when they are needed. So of what the console has to open
/// for the folders, only what belongs to the last path stays open, and not everything at once: that
/// would lock hundreds of save data and programs, which the system itself needs, too.
NodePtr sparing(const NodePtr& root);

struct TreeSize {
    u64 files = 0, folders = 0, bytes = 0;
};
/// Counts everything below a node. Folders that cannot be read add to `problems`, if given.
/// `counting` hears after each folder how far it is.
TreeSize measure(const NodePtr& node, const std::atomic<bool>* cancel = nullptr, std::vector<std::string>* problems = nullptr,
    const std::function<void(const TreeSize&)>& counting = nullptr);

} // namespace yadt
