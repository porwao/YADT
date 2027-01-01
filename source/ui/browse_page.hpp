// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "../core/node.hpp"

#include <functional>

namespace yadt::ui {

/// Shows the folder that `make` returns, to look around in it, to see or hear what is in its files, and to
/// save single files or folders to the SD card. `make` runs in a thread of its own; what is missing is in the job's problems.
void browse(const std::string& title, std::function<NodePtr(Job&)> make);

} // namespace yadt::ui
