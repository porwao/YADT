// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/job.hpp"
#include "../core/update.hpp"

namespace yadt::console {

/// The update of a game that is installed now. Throws an Error when there is none.
UpdateInfo installedUpdate(u64 application, const std::string& name);

/// Has the console's system share the installed update of this one game. `peer`: the only address
/// that may fetch it, in network order. The sharing ends with the object.
class UpdateShare {
public:
    static constexpr u16 Port = 55556;
    UpdateShare(u64 application, u32 peer);
    ~UpdateShare();
    UpdateShare(const UpdateShare&) = delete;
    UpdateShare& operator=(const UpdateShare&) = delete;
    /// Throws an Error if the system gave up.
    void check() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};

/// Connects to this console's own system, to save an update on the console itself.
ConnectUpdate connectToSystem(u64 application);

/// Why this update should not be installed; empty when nothing speaks against it. A game whose
/// update needs a newer firmware does not start any more, so this must be asked first.
std::string installProblem(const UpdateInfo& update);

/// Has the console's system install a saved update, for the one game that it belongs to. The system
/// checks and writes everything itself; YADT only hands it the files. Call only after the user agreed.
void installUpdate(const UpdatePackage& package, Job& job);

} // namespace yadt::console
