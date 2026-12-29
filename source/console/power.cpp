// SPDX-License-Identifier: GPL-3.0-or-later
#include "power.hpp"

#include "../core/common.hpp"
#include "../core/log.hpp"

#include <switch.h>

namespace yadt::console {

Power power()
{
    Power power;
    if (R_FAILED(psmInitialize()))
        return power;
    u32 percent = 0;
    PsmChargerType charger = PsmChargerType_Unconnected;
    if (R_SUCCEEDED(psmGetChargerType(&charger)) && R_SUCCEEDED(psmGetBatteryChargePercentage(&percent))) {
        power.battery = percent;
        power.charger = charger != PsmChargerType_Unconnected;
    }
    psmExit();
    return power;
}

static bool blockHome(bool on)
{
    // Short and long presses: the long one leads to the sleep mode.
    const Result result = on ? appletBeginBlockingHomeButtonShortAndLongPressed(0) : appletEndBlockingHomeButtonShortAndLongPressed();
    logLine(std::string("HOME button ") + (on ? "blocked: " : "free: ") + resultText(result));
    return R_SUCCEEDED(result);
}

HomeLock::HomeLock()
{
    if (!blockHome(true))
        return;
    locked_ = true;
    thread_ = std::thread([this] {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!ending_) {
            alive_ = false;
            if (!wake_.wait_for(lock, std::chrono::minutes(Minutes), [this] { return alive_ || ending_; })) {
                logLine("Nothing has moved for " + std::to_string(Minutes) + " minutes");
                break;
            }
        }
        blockHome(false);
        locked_ = false;
    });
}

HomeLock::~HomeLock()
{
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        ending_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable())
        thread_.join();
}

void HomeLock::alive()
{
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        alive_ = true;
    }
    wake_.notify_all();
}

bool HomeLock::locked() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return locked_;
}

} // namespace yadt::console
