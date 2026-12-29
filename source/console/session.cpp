// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.hpp"

#include "../core/log.hpp"
#include "../core/net.hpp"
#include "../core/output.hpp"

#include <switch.h>
#include <sys/statvfs.h>
#include <vector>

namespace yadt::console {

const char* const Root = "sdmc:/yadt";

static std::vector<void (*)()> running;

static void use(const char* name, Result result, void (*exit)())
{
    if (R_SUCCEEDED(result))
        running.push_back(exit);
    else
        logLine(std::string("Service ") + name + " is not available: " + resultText(result));
}

static Result startSockets()
{
    SocketInitConfig config = *socketGetDefaultInitConfig();
    config.tcp_tx_buf_size = config.tcp_rx_buf_size = 0x40000;
    config.tcp_tx_buf_max_size = config.tcp_rx_buf_max_size = 0x100000;
    config.num_bsd_sessions = 12; // One for each connection that sends at the same time.
    const Result result = socketInitialize(&config);
    if (R_SUCCEEDED(result))
        return result;
    logLine("Large network buffers refused (" + resultText(result) + "), using the usual ones");
    return socketInitializeDefault();
}

void startServices()
{
    makeFolders(Root);
    openLog(std::string(Root) + "/yadt.log");
    logLine("YADT " APP_VERSION " started");
    use("ns", nsInitialize(), nsExit);
    use("ncm", ncmInitialize(), ncmExit);
    use("sockets", startSockets(), socketExit);
    use("nifm", nifmInitialize(NifmServiceType_User), nifmExit);
}

void stopServices()
{
    for (auto exit = running.rbegin(); exit != running.rend(); ++exit)
        (*exit)();
    running.clear();
    logLine("YADT ended");
}

std::string ownAddress()
{
    u32 address = 0;
    return R_SUCCEEDED(nifmGetCurrentIpAddress(&address)) && address ? addressText(address) : "";
}

u64 freeSpace(const std::string& folder)
{
    struct statvfs info;
    if (statvfs(folder.c_str(), &info))
        return ~0ULL; // Unknown: let the writing find out.
    return static_cast<u64>(info.f_bavail) * info.f_frsize;
}

void keepAwake(bool on)
{
    appletSetAutoSleepDisabled(on);
    appletSetMediaPlaybackState(on);
}

} // namespace yadt::console
