// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/node.hpp"

#include <borealis.hpp>

namespace yadt::ui {

/// Where a page is: the names from the top on.
using Path = std::vector<std::string>;

/// Where a file is, for somebody who looks at it.
struct Place {
    Path path;   ///< Of its folder. Below this, what is saved goes to the SD card.
    Nodes above; ///< The same folders themselves.
    std::shared_ptr<const Nodes> around; ///< All entries of its folder, if the next ones can be looked at as well,
    std::size_t index = 0;               ///< and which of them it is.
};

/// The page around something that fills it.
class ContentPage {
public:
    virtual ~ContentPage() = default;
    virtual brls::AppletFrame& frame() = 0;
    /// The title, something about it on the right, and a text at the bottom left.
    virtual void describe(const std::string& title, const std::string& about, const std::string& footer) = 0;
};

/// Something that fills a page and works in a thread of its own.
class Content {
public:
    virtual ~Content() = default;
    /// Asks the thread to end, and returns whether it has.
    virtual bool stopped() = 0;
};

/// Saves a file to the SD card, below the folder for what somebody has picked.
void savePicked(const NodePtr& node, const Path& folder);

} // namespace yadt::ui
