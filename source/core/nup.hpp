// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "archive.hpp"
#include "output.hpp"

namespace yadt {

/// Shown wherever NUP can be chosen, and in the README.
extern const char* const NupWarning;

/// One package in a NUP file.
struct NupPackage {
    enum Kind : u8 { Base = 0, Update = 1, AddOn = 2 };
    Kind kind = Base;
    u64 id = 0;
    u32 version = 0;
    NodePtr exefs, romfs; ///< Folders; null when it has none.
    Bytes nacp;
    std::vector<std::pair<std::string, Bytes>> icons; ///< By language code.
    std::string name; ///< For add-ons, which have no control data.
};

/// A NUP file as it would be on disk, not compressed. The format wants a hash of every file at its
/// start, so everything is read once here, and again when the file is.
NodePtr nupOf(std::string name, const std::vector<NupPackage>& packages, const std::string& language, Job& job);

/// Writes a NUP file with each file compressed on its own (Zstandard, level 3).
void writeNup(OutputFile& out, const std::vector<NupPackage>& packages, const std::string& language, Job& job);

} // namespace yadt
