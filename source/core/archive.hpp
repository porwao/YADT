// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "node.hpp"

namespace yadt {

/// Describes a file as a row of parts: bytes in memory and other files. The result can be read at
/// any place without being stored anywhere.
class Image {
public:
    void bytes(Bytes data);
    void zeros(u64 count);
    void file(NodePtr node);
    u64 size() const { return size_; }
    /// The described file. `this` must not change any more.
    static NodePtr node(std::string name, std::shared_ptr<const Image> image);

private:
    struct Part {
        u64 offset;
        u64 size;
        std::shared_ptr<const Bytes> data; ///< Null: zeros, or `node`.
        NodePtr node;
    };
    std::vector<Part> parts_;
    u64 size_ = 0;
    friend class ImageReader;
};

/// A TAR with everything below `folder`, which itself becomes `prefix` in it. It exists only as a
/// description, but its size is known, so transfers show progress and can resume. Listing the
/// folders happens here. `cancel` stops that.
///
/// Without `problem`, one unreadable file ends everything. With it, such a file is told to `problem`
/// and its place filled with zeros, as its size stands in the TAR already.
using TarProblem = std::function<void(const std::string&)>;
NodePtr tarOf(std::string name, const NodePtr& folder, const std::string& prefix, const std::atomic<bool>* cancel = nullptr,
    TarProblem problem = nullptr);

/// The container of an NSP (PFS0) with these files.
NodePtr nspOf(std::string name, const Nodes& files);

/// The files of a PFS0, such as an NSP.
Nodes openPfs0(const NodePtr& file);

/// The files in a RomFS, given as the raw image.
///
/// Reads the console's data directly instead of through a mounted device, which limits paths to
/// 768 bytes and the number of games open at once.
Nodes openRomfs(const NodePtr& image);
/// Whether it has the header of a RomFS, with tables that fit in it. A game that was downloaded together
/// with an update can lack what the update replaces, and the console gives out anything in its place.
bool isRomfs(const NodePtr& image);

} // namespace yadt
