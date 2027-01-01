// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <string>

namespace yadt::ui {

/// What is typed decides which keys there are, and what counts as done.
enum class Typing { Link, Name };

/// Opens a keyboard with `text` to change. `done` gets the new text after the page has closed, and only if the user is
/// done and did not go back. This is YADT's own keyboard: the system's is an app of its own, which an app has to wait for.
void typeText(const std::string& title, const std::string& text, Typing kind, std::function<void(const std::string&)> done);

} // namespace yadt::ui
