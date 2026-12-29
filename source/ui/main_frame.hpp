// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "even.hpp"

namespace yadt::ui {

class MainFrame : public Even<brls::TabFrame> {
public:
    MainFrame();
};

} // namespace yadt::ui
