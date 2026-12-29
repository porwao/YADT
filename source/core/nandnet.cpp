// SPDX-License-Identifier: GPL-3.0-or-later
//
// The protocol is that of cheeky-nands (https://github.com/aveao/cheeky-nands), Copyright (c) 2026
// ave, MIT License: see licenses/cheeky-nands.txt.
#include "nandnet.hpp"

#include "output.hpp"
#include "sha256.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace yadt {

static void refuse(Socket& socket, u32 code, const std::string& why)
{
    char text[16];
    std::snprintf(text, sizeof(text), "ERR %08x ", code);
    socket.send(text + why + "\n");
}

static void serve(Socket& socket, const std::vector<Partition>& partitions, Traffic& traffic)
{
    while (true) {
        std::string line;
        char c;
        while (true) {
            if (!socket.receiveSome(&c, 1))
                return;
            if (c == '\n')
                break;
            if (c != '\r')
                line += c;
            if (line.size() > 200)
                return;
        }
        char text[200];
        if (line == "PING") {
            socket.send(std::string("PONG\n"));
            continue;
        }
        if (line == "LIST") {
            for (const auto& partition : partitions) {
                std::snprintf(text, sizeof(text), "PART %u %d %" PRIu64 " %08x ", partition.id, partition.image ? 1 : 0, partition.size, partition.result);
                socket.send(text + partition.name + "\n");
            }
            socket.send(std::string("END\n"));
            continue;
        }
        const bool read = !line.compare(0, 5, "READ ");
        unsigned id;
        u64 start, length;
        char extra;
        if ((!read && line.compare(0, 5, "HASH ")) || std::sscanf(line.c_str() + 5, "%u %" SCNu64 " %" SCNu64 "%c", &id, &start, &length, &extra) != 3) {
            refuse(socket, 0, "unknown request");
            continue;
        }
        const auto partition = std::find_if(partitions.begin(), partitions.end(), [id](const Partition& p) { return p.id == id; });
        if (partition == partitions.end() || !partition->image) {
            refuse(socket, partition == partitions.end() ? 0 : partition->result, "open");
            continue;
        }
        if (start > partition->size || length > partition->size - start) {
            refuse(socket, 0, "range");
            continue;
        }
        if (!length)
            length = partition->size - start;
        traffic.busyWith(partition->name);
        const auto reader = partOf(std::make_shared<SharedReader>(partition->image->open()), start, length);
        std::snprintf(text, sizeof(text), "OK %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", start, length, partition->size);
        socket.send(std::string(text));
        Sha256 hash;
        const Job job;
        stream(*reader, length, job, [&](const u8* data, std::size_t size) {
            hash.update(data, size);
            if (read) {
                socket.send(data, size);
                traffic.bytes += size;
            } else if (socket.stopFlag() && *socket.stopFlag())
                throw Cancelled();
        });
        const auto digest = hash.finish();
        socket.send("SHA256 " + hex(digest.data(), digest.size()) + "\n");
        traffic.files++;
    }
}

void NandServer::start(u16 port, std::vector<Partition> partitions)
{
    server_.start(port, 4, [this, partitions = std::move(partitions)](Socket& socket) { serve(socket, partitions, traffic); });
}

} // namespace yadt
