// SPDX-License-Identifier: GPL-3.0-or-later
#include "lookup.hpp"

#include "link.hpp"
#include "net.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <random>
#include <sys/socket.h>

namespace yadt {

u32 addressIn(const std::string& host)
{
    u8 part[4];
    std::size_t at = 0;
    for (int i = 0; i < 4; i++) {
        const std::size_t end = i < 3 ? host.find('.', at) : host.size();
        if (end == std::string::npos || end == at || end - at > 3 || host.find_first_not_of("0123456789", at) < end)
            return 0;
        const unsigned long value = std::stoul(host.substr(at, end - at));
        if (value > 255)
            return 0;
        part[i] = static_cast<u8>(value);
        at = end + 1;
    }
    u32 address;
    std::memcpy(&address, part, 4);
    return address;
}

namespace {

u16 number(const Bytes& data, std::size_t at) { return static_cast<u16>(data[at] << 8 | data[at + 1]); }

Bytes question(const std::string& host, u16 id)
{
    // One question, and "please ask others for me".
    Bytes out = { static_cast<u8>(id >> 8), static_cast<u8>(id), 1, 0, 0, 1, 0, 0, 0, 0, 0, 0 };
    for (std::size_t at = 0; at <= host.size();) {
        const std::size_t end = std::min(host.find('.', at), host.size());
        if (end == at || end - at > 63)
            throw Error("\"" + host + "\" is not the name of a server");
        out.push_back(static_cast<u8>(end - at));
        out.insert(out.end(), host.begin() + at, host.begin() + end);
        at = end + 1;
    }
    out.insert(out.end(), { 0, 0, 1, 0, 1 }); // An address, in the internet.
    return out;
}

/// Behind a name in an answer.
std::size_t skipName(const Bytes& data, std::size_t at)
{
    while (at < data.size()) {
        if (data[at] >= 0xc0)
            return at + 2;
        if (!data[at])
            return at + 1;
        at += data[at] + 1;
    }
    return at;
}

/// What an answer says. `known`: there is such a server.
struct Answer {
    bool valid = false, known = true;
    std::vector<u32> addresses;
};

Answer readAnswer(const Bytes& data, const Bytes& asked)
{
    Answer answer;
    // The same number, an answer, and to the same question.
    if (data.size() < asked.size() || data[0] != asked[0] || data[1] != asked[1] || !(data[2] & 0x80) || number(data, 4) != 1)
        return answer;
    for (std::size_t i = 12; i < asked.size(); i++)
        if (lowerCase(std::string(1, data[i])) != lowerCase(std::string(1, asked[i])))
            return answer;
    const int result = data[3] & 15;
    if (result && result != 3)
        return answer; // This server has a problem. Another one may know it.
    answer.valid = true;
    answer.known = !result;
    std::size_t at = asked.size();
    for (int left = number(data, 6); left > 0; left--) {
        at = skipName(data, at);
        if (at + 10 > data.size())
            break;
        const u16 type = number(data, at), size = number(data, at + 8);
        at += 10;
        if (at + size > data.size())
            break;
        if (type == 1 && size == 4) {
            u32 address;
            std::memcpy(&address, &data[at], 4);
            answer.addresses.push_back(address);
        }
        at += size;
    }
    return answer;
}

} // namespace

std::vector<u32> lookUp(const std::string& host, const std::vector<u32>& servers, const std::atomic<bool>* stop, u16 port)
{
    constexpr int Rounds = 3, SliceMs = 100;
    std::random_device random;
    for (int round = 0; round < Rounds; round++)
        for (const u32 server : servers) {
            const Bytes asked = question(host, static_cast<u16>(random()));
            Socket socket(::socket(AF_INET, SOCK_DGRAM, 0));
            if (!socket)
                throw Error("Cannot open a network connection");
            sockaddr_in to = {};
            to.sin_family = AF_INET;
            to.sin_port = htons(port);
            to.sin_addr.s_addr = server;
            // Connected, it takes answers from this server only.
            if (connect(socket.file(), reinterpret_cast<sockaddr*>(&to), sizeof(to)) || ::send(socket.file(), asked.data(), asked.size(), 0) < 0)
                continue;
            const int patience = 1000 + 1000 * round;
            for (int waited = 0; waited < patience; waited += SliceMs) {
                if (stop && *stop)
                    throw Cancelled();
                if (!socket.readable(SliceMs))
                    continue;
                Bytes data(1500);
                const ssize_t size = recv(socket.file(), data.data(), data.size(), 0);
                if (size < 0)
                    break; // Nobody there.
                data.resize(size);
                const Answer answer = readAnswer(data, asked);
                if (!answer.valid) {
                    if (data.size() >= 4 && data[0] == asked[0] && data[1] == asked[1])
                        break;
                    continue;
                }
                if (!answer.known)
                    throw Error("There is no server with the name " + host);
                if (answer.addresses.empty())
                    throw Error("The server " + host + " cannot be reached by the console: it only has an IPv6 address");
                for (const u32 address : answer.addresses) {
                    const u8 first = *reinterpret_cast<const u8*>(&address);
                    if (!first || first == 127) // What block lists answer, such as 90DNS.
                        throw Error("The name server in the console's network settings blocks " + host);
                }
                return answer.addresses;
            }
        }
    throw NoAnswer("The name of the server " + host + " could not be looked up. Is the console connected to the internet?");
}

} // namespace yadt
