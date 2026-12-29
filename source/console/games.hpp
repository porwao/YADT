// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/game.hpp"
#include "../core/job.hpp"

#include <map>
#include <set>

namespace yadt::console {

struct InstalledAddOn {
    u64 id = 0;
    u32 version = 0;
};

/// A game on this console, for the list.
struct Title {
    u64 id = 0;
    std::string name, publisher, displayVersion;
    Bytes icon;               ///< JPEG; empty if the console has none.
    bool cartridge = false;
    u32 version = 0;          ///< Of the base game.
    u32 updateVersion = 0;    ///< 0: no update installed.
    std::vector<InstalledAddOn> addOns;
};

/// All games, by name. A game without a readable name is listed by its ID.
std::vector<Title> listTitles(const Job& job);

/// How large the files of each game, update and add-on are, by ID, as they are stored.
std::map<u64, u64> storedSizes(const Job& job);

struct Choice {
    bool game = true;         ///< Only for encryptedGame: not just its update and DLC.
    bool update = true;       ///< With the installed update, else the game as it was at first.
    bool addOns = true;
    std::set<u64> programs;   ///< Which programs of the game; empty: all.
};

/// The programs of a game, to choose from: ID and label.
std::vector<std::pair<u64, std::string>> programsOf(const Title& title);

/// Whether YADT was started in the place of this game. The console gives out the data (RomFS) of game
/// and update as one only then.
bool canJoin(const Title& title);

/// Opens what was chosen of one game. Parts that cannot be read are in its problems. Where the
/// console does not give out the updated data, it has the base game, and the update's program files
/// next to it.
GameContent readGame(const Title& title, const Choice& choice, Job& job);

/// The encrypted files of the game, its update and DLC as the console stores them, one NSP or folder
/// for each. Without licences (tickets). Whether a Switch 2 allows this is not known.
NodePtr encryptedGame(const Title& title, const Choice& choice, bool nsp, Job& job);

/// Mods for this game that kaiHEN lays over its files, and that would end up in the dump.
std::vector<std::string> modsOf(u64 id);

} // namespace yadt::console
