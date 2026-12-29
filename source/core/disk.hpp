// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "node.hpp"

namespace yadt {

/// A file or folder on the SD card as part of a tree. Read anew each time somebody looks.
/// Null when there is nothing at `path`.
NodePtr diskNode(std::string name, const std::string& path);

} // namespace yadt
