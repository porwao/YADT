// SPDX-License-Identifier: GPL-3.0-or-later
#include "node.hpp"

namespace yadt {

NodePtr Node::file(std::string name, u64 size, Open open)
{
    auto node = std::shared_ptr<Node>(new Node);
    node->name_ = std::move(name);
    node->size_ = size;
    node->open_ = std::move(open);
    return node;
}

NodePtr Node::data(std::string name, Bytes content)
{
    const auto shared = std::make_shared<const Bytes>(std::move(content));
    return file(std::move(name), shared->size(), [shared] { return std::make_unique<MemoryReader>(shared); });
}

NodePtr Node::text(std::string name, const std::string& content)
{
    return data(std::move(name), Bytes(content.begin(), content.end()));
}

NodePtr Node::folder(std::string name, Nodes children)
{
    auto node = std::shared_ptr<Node>(new Node);
    node->name_ = std::move(name);
    node->folder_ = true;
    node->listed_ = true;
    node->children_ = std::move(children);
    return node;
}

NodePtr Node::folder(std::string name, List list, bool keep)
{
    auto node = std::shared_ptr<Node>(new Node);
    node->name_ = std::move(name);
    node->folder_ = true;
    node->keep_ = keep;
    node->list_ = std::move(list);
    return node;
}

NodePtr Node::renamed(const NodePtr& node, std::string name)
{
    if (node->folder_)
        return folder(std::move(name), [node] { return node->children(); }, false);
    return file(std::move(name), node->size_, [node] { return node->open(); });
}

Nodes Node::children() const
{
    if (!folder_)
        throw Error(name_ + " is a file");
    if (!keep_)
        return list_();
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!listed_) {
        children_ = list_(); // Listed anew next time if this throws.
        listed_ = true;
    }
    return children_;
}

ReaderPtr Node::open() const
{
    if (folder_ || !open_)
        throw Error(name_ + " is a folder");
    return open_();
}

Bytes Node::readAll(u64 limit) const
{
    if (size_ > limit)
        throw Error(name_ + " is too large");
    Bytes content(size_);
    if (size_)
        open()->read(0, content.data(), content.size());
    return content;
}

void MemoryReader::read(u64 offset, void* data, std::size_t size)
{
    if (offset > data_->size() || size > data_->size() - offset)
        throw Error("Read past the end");
    if (size)
        std::memcpy(data, data_->data() + offset, size);
}

void SharedReader::read(u64 offset, void* data, std::size_t size)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    reader_->read(offset, data, size);
}

namespace {
class PartReader : public Reader {
public:
    PartReader(std::shared_ptr<SharedReader> whole, u64 offset, u64 size) : whole_(std::move(whole)), offset_(offset), size_(size) {}
    void read(u64 offset, void* data, std::size_t size) override
    {
        if (offset > size_ || size > size_ - offset)
            throw Error("Read past the end");
        if (size)
            whole_->read(offset_ + offset, data, size);
    }
private:
    std::shared_ptr<SharedReader> whole_;
    u64 offset_, size_;
};
} // namespace

ReaderPtr partOf(std::shared_ptr<SharedReader> whole, u64 offset, u64 size)
{
    return std::make_unique<PartReader>(std::move(whole), offset, size);
}

NodePtr childOf(const NodePtr& folder, const std::string& name)
{
    if (!folder || !folder->isFolder())
        return nullptr;
    for (const auto& child : folder->children())
        if (child->name() == name)
            return child;
    return nullptr;
}

NodePtr find(const NodePtr& root, const std::string& path)
{
    NodePtr node = root;
    for (std::size_t at = 0; node && at < path.size();) {
        std::size_t end = path.find('/', at);
        if (end == std::string::npos)
            end = path.size();
        if (end > at)
            node = childOf(node, path.substr(at, end - at));
        at = end + 1;
    }
    return node;
}

namespace {

using Path = std::vector<std::string>;

/// Follows paths from the root, and keeps the folders on the way to the last one.
class Walker : public std::enable_shared_from_this<Walker> {
public:
    explicit Walker(NodePtr root) : root_(std::move(root)) {}

    Nodes list(const Path& path)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        Nodes nodes;
        for (const auto& child : walk(path, path.size())) {
            Path inside = path;
            inside.push_back(child->name());
            nodes.push_back(child->isFolder() ? folder(child->name(), std::move(inside))
                                              : Node::file(child->name(), child->size(), [self = shared_from_this(), inside] { return self->open(inside); }));
        }
        return nodes;
    }

    NodePtr folder(std::string name, Path path)
    {
        return Node::folder(std::move(name), [self = shared_from_this(), path = std::move(path)] { return self->list(path); }, false);
    }

private:
    ReaderPtr open(const Path& path)
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return named(walk(path, path.size() - 1), path.back())->open();
    }

    static const NodePtr& named(const Nodes& nodes, const std::string& name)
    {
        for (const auto& node : nodes)
            if (node->name() == name)
                return node;
        throw Error(name + " is not there any more");
    }

    /// What the folder that the first `depth` parts of the path lead to has in it.
    const Nodes& walk(const Path& path, std::size_t depth)
    {
        std::size_t same = 0;
        while (same < depth && same < path_.size() && path_[same] == path[same])
            same++;
        path_.resize(same);
        if (lists_.empty())
            lists_.push_back(root_->children());
        lists_.resize(same + 1);
        for (std::size_t i = same; i < depth; i++) {
            const NodePtr next = named(lists_[i], path[i]); // Not a reference: the list may move.
            lists_.push_back(next->children());
            path_.push_back(path[i]);
        }
        return lists_.back();
    }

    const NodePtr root_;
    std::mutex mutex_;
    Path path_;
    std::vector<Nodes> lists_; ///< Of the root, and of each folder on `path_`.
};

} // namespace

NodePtr sparing(const NodePtr& root)
{
    return root->isFolder() ? std::make_shared<Walker>(root)->folder(root->name(), {}) : root;
}

static void measureInto(const NodePtr& node, const std::string& path, TreeSize& total, const std::atomic<bool>* cancel,
    std::vector<std::string>* problems, const std::function<void(const TreeSize&)>& counting)
{
    if (cancel && *cancel)
        throw Cancelled();
    if (!node->isFolder()) {
        total.files++;
        total.bytes += node->size();
        return;
    }
    total.folders++;
    Nodes children;
    try {
        children = node->children();
    } catch (const Cancelled&) {
        throw;
    } catch (const Error& error) {
        if (!problems)
            throw;
        problems->push_back(path + ": " + error.what());
        return;
    }
    for (const auto& child : children)
        measureInto(child, path + "/" + child->name(), total, cancel, problems, counting);
    if (counting)
        counting(total);
}

TreeSize measure(const NodePtr& node, const std::atomic<bool>* cancel, std::vector<std::string>* problems, const std::function<void(const TreeSize&)>& counting)
{
    TreeSize total;
    measureInto(node, node->name(), total, cancel, problems, counting);
    return total;
}

} // namespace yadt
