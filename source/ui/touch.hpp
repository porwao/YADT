// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace yadt::ui {

/// Makes the touchscreen work: tapping does what the button would do, and dragging scrolls. borealis
/// knows buttons only. Call it once in every round of the main loop.
void handleTouch();

} // namespace yadt::ui
