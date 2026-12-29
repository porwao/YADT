// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse.hpp"

#include <algorithm>

namespace yadt {

Nodes inOrder(Nodes nodes)
{
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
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

std::string folderForPicked(const std::vector<std::string>& path)
{
    std::string folder = "Files";
    for (const auto& name : path)
        folder += "/" + escapeName(name);
    return folder;
}

} // namespace yadt
