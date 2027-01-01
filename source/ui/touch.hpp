// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace yadt::ui {

/// In the units of the interface.
struct Point {
    float x = 0, y = 0;
};

/// A view that does something of its own with fingers on it.
class Touchable {
public:
    virtual ~Touchable() = default;
    /// The first finger comes down, and the last one goes away.
    virtual void touchBegins(Point) {}
    virtual void touchEnds() {}
    /// Called in every round while there are fingers. `at`: where they are, in the middle between two. `moved`: how
    /// far they came since the last round. `zoom`: how much further apart they are than then, 1 for one finger.
    virtual void touched(Point at, Point moved, float zoom) = 0;
};

/// Makes the touchscreen work: tapping does what the button would do, and dragging scrolls. borealis
/// knows buttons only. Call it once in every round of the main loop.
void handleTouch();

} // namespace yadt::ui
