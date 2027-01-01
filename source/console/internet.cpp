// SPDX-License-Identifier: GPL-3.0-or-later
#include "internet.hpp"

#include "../core/log.hpp"
#include "../core/lookup.hpp"
#include "session.hpp"

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <switch.h>

namespace yadt::console {

/// Takes as long as the system likes, so this is only for when it does not say which name servers there are.
static std::vector<u32> askSystem(const std::string& host)
{
    addrinfo hints = {}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    const int error = getaddrinfo(host.c_str(), nullptr, &hints, &found);
    std::vector<u32> addresses;
    for (const addrinfo* one = found; !error && one; one = one->ai_next)
        if (one->ai_family == AF_INET)
            addresses.push_back(reinterpret_cast<const sockaddr_in*>(one->ai_addr)->sin_addr.s_addr);
    if (!error)
        freeaddrinfo(found);
    if (addresses.empty())
        throw NoAnswer("The address of the server " + host + " was not found (" + std::to_string(error) + ")");
    return addresses;
}

std::vector<u32> lookUp(const std::string& host, const std::atomic<bool>* stop)
{
    if (ownAddress().empty())
        throw NoAnswer("The console is not connected to the internet");
    u32 server[2] = {};
    const Result result = nifmGetCurrentIpConfigInfo(nullptr, nullptr, nullptr, &server[0], &server[1]);
    std::vector<u32> servers;
    for (const u32 address : server)
        if (R_SUCCEEDED(result) && address && (servers.empty() || servers[0] != address))
            servers.push_back(address);
    if (!servers.empty())
        return yadt::lookUp(host, servers, stop);
    logLine("The name servers are unknown (" + resultText(result) + "), asking the system");
    return askSystem(host);
}

} // namespace yadt::console
