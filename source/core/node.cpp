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
