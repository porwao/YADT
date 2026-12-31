// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "../core/node.hpp"
#include "../core/sharing.hpp"

#include <borealis.hpp>
#include <functional>

namespace yadt::ui {

struct Settings {
    bool verify = false;        ///< Read every file back after writing.
    bool checksums = true;
    bool code = true;           ///< Ask for a code over the network.
    bool receive = false;       ///< Take updates from the PC.
    bool grid = false;          ///< The games as icons instead of a list.
    bool tar = false;           ///< One TAR instead of a folder.
    void load();
    void save() const;
};
Settings& settings();

void showDialog(const std::string& text);
/// One to three buttons; three have the first one on top. An answer without a function only closes.
void askWhich(const std::string& text, const std::vector<std::pair<std::string, std::function<void()>>>& answers);
/// Runs `confirmed` only if the user picks "Continue".
void askFirst(const std::string& text, std::function<void()> confirmed);

/// Runs something long with its progress on the screen. B stops it. `work` runs in a thread of its
/// own and returns the text for the end.
void runJob(const std::string& title, std::function<std::string(Job&)> work);
/// Whether a folder becomes one TAR on the SD card.
enum class Pack { AsSet, Never, Always };
/// Saves a file or folder below `folder` on the SD card, with progress. `make` runs in the thread.
void saveToCard(const std::string& title, const std::string& folder, std::function<NodePtr(Job&)> make, Pack pack = Pack::AsSet);

/// Hands out a tree until the user presses B, and shows how to get at it.
struct ShareRequest {
    std::string title;
    std::function<NodePtr(Job&)> make;
    bool usb = false, network = true;
    std::vector<Partition> partitions;
};
void share(ShareRequest request);

/// Asks whether to install an update file on the SD card, and does it.
void offerInstall(const std::string& path);

} // namespace yadt::ui
