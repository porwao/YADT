// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace screen {

/// Makes Borealis draw on the whole window. Call it once, after Application::init.
///
/// GLFW opens a 1920x1080 window and, in handheld mode, has Borealis draw on
/// the lower left 1280x720 of it only. On Switch 1 the window's crop then
/// enlarges that part to the screen. The Switch 2 driver shows the window
/// without the crop.
void fill();

} // namespace screen
