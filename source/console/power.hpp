// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <condition_variable>
#include <mutex>
#include <thread>

namespace yadt::console {

struct Power {
    int battery = -1;     ///< Percent; below 0: unknown.
    bool charger = false; ///< Whether it is plugged in. Only right when `battery` is known.
};
Power power();

/// Blocks the HOME button while it lives.
///
/// If the app should hang, a blocked HOME button would leave only a forced shutdown, which is
/// dangerous for a console with kaiHEN. So the button works again when `alive` was not called for
/// some minutes. A thread of its own looks after that.
class HomeLock {
public:
    static constexpr int Minutes = 5;
    HomeLock();
    ~HomeLock();
    HomeLock(const HomeLock&) = delete;
    HomeLock& operator=(const HomeLock&) = delete;
    /// Something has moved.
    void alive();
    /// False after too long a silence. It stays that way.
    bool locked() const;
private:
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool ending_ = false, alive_ = false, locked_ = false;
    std::thread thread_;
};

} // namespace yadt::console
