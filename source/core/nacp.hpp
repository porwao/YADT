// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

namespace yadt {

/// What a game says about itself in its control data (NACP).
struct Nacp {
    struct Name {
        std::string language; ///< "en-us", as in the names of icon files in lower case.
        std::string name, publisher;
    };
    std::vector<Name> names;
    std::string displayVersion;

    /// The entry for a language, or else the first one that is there.
    const Name* best(const std::string& language) const;
};

constexpr std::size_t NacpSize = 0x4000;

/// Reads the texts. Games made for firmware 21 or newer can have them compressed, which
/// libounce's own function takes for a name.
Nacp parseNacp(const Bytes& data);

/// The language code of an icon file, "icon_AmericanEnglish.dat" -> "en-us"; empty if unknown.
std::string iconLanguage(const std::string& fileName);

} // namespace yadt
