// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../console/games.hpp"

#include <borealis.hpp>

namespace yadt::ui {

/// The YOLO Dump: everything that YADT can dump. Shows how large that is before anything starts.
brls::View* yoloTab(const std::vector<console::Title>& titles);

} // namespace yadt::ui
