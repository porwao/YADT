// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse.hpp"

#include <algorithm>

namespace yadt {

static char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

/// In small letters, and with what it is packed with: ".bntx.zs".
static std::string endingOf(const std::string& name)
{
    std::string ending = name.substr(std::min(name.rfind('.'), name.size()));
    std::transform(ending.begin(), ending.end(), ending.begin(), lower);
    if (ending == ".zs" || ending == ".zst" || ending == ".zstd")
        return endingOf(name.substr(0, name.size() - ending.size())) + ending;
    return ending;
}

Nodes inOrder(Nodes nodes)
{
    std::stable_sort(nodes.begin(), nodes.end(), [&](const NodePtr& a, const NodePtr& b) {
        if (a->isFolder() != b->isFolder())
            return a->isFolder();
        return std::lexicographical_compare(a->name().begin(), a->name().end(), b->name().begin(), b->name().end(),
            [&](char x, char y) { return static_cast<u8>(lower(x)) < static_cast<u8>(lower(y)); });
    });
    return nodes;
}

std::vector<std::pair<std::size_t, std::size_t>> groupsOf(std::size_t count)
{
    std::vector<std::pair<std::size_t, std::size_t>> groups;
    if (count <= MostEntries)
        return groups;
    std::size_t size = GroupSize;
    while ((count + size - 1) / size > GroupSize)
        size *= GroupSize;
    for (std::size_t first = 0; first < count; first += size)
        groups.emplace_back(first, std::min(first + size, count));
    return groups;
}

std::optional<std::size_t> neighbour(const Nodes& nodes, std::size_t index, bool forward)
{
    const std::string ending = endingOf(nodes.at(index)->name());
    for (std::size_t i = index; forward ? ++i < nodes.size() : i-- > 0;)
        if (!nodes[i]->isFolder() && endingOf(nodes[i]->name()) == ending)
            return i;
    return std::nullopt;
}

std::string folderForPicked(const std::vector<std::string>& path)
{
    std::string folder = "Files";
    for (const auto& name : path)
        folder += "/" + escapeName(name);
    return folder;
}

} // namespace yadt
