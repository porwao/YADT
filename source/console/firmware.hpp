// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "../core/node.hpp"

namespace yadt::console {

/// "22.1.0"; empty when the console does not tell.
std::string firmwareVersion();
/// The installed firmware as the encrypted files it was installed from: <content ID>.nca, and
/// .cnmt.nca for the lists of files. Throws an Error when the list cannot be read.
NodePtr firmwareFolder(const Job& job);

/// The files of the firmware's data titles, decrypted, by title ID.
NodePtr systemDataFolder();
/// The firmware's programs, decrypted: for each one its program files (exefs) and, where it has any,
/// its data (romfs).
NodePtr systemProgramsFolder();
/// All sounds in the two above, as WAV files, together with the files they are from.
NodePtr systemSounds(Job& job);

} // namespace yadt::console
