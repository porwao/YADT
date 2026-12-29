// SPDX-License-Identifier: GPL-3.0-or-later
#include "sharing.hpp"

#include "log.hpp"
#include "output.hpp"

#include <algorithm>
#include <random>

#ifndef APP_VERSION
#define APP_VERSION "test"
#endif

namespace yadt {

std::string newCode()
{
    std::random_device random;
    std::string code;
    for (int i = 0; i < 6; i++)
        code += static_cast<char>('0' + random() % 10);
    return code;
}

void Sharing::start(Options options)
{
    stop();
    options_ = std::move(options);
    problems_.clear();
    yoloDone_ = false;
    const auto attempt = [this](const char* what, const std::function<void()>& run) {
        try {
            run();
            running_ = true;
        } catch (const Error& error) {
            problems_.push_back(std::string(what) + ": " + error.what());
            logLine(problems_.back());
        }
    };
    if (!options_.inbox.empty())
        makeFolders(options_.inbox);
    if (options_.usb)
        attempt("USB", [this] { mtp_.start(options_.root, options_.inbox, [this](const std::string& path) { add(path); }); });
    if (options_.http)
        attempt("Browser", [this] {
            http_.start(options_.httpPort, options_.root, options_.code, [this](const HttpRequest& request, Socket& socket) { return api(request, socket); },
                !options_.inbox.empty());
        });
    if (options_.ftp)
        attempt("FTP", [this] { ftp_.start(options_.ftpPort, options_.root, options_.code); });
    // The protocol of cheeky-nands knows no code, so with one, the images are only in the tree.
    if (!options_.partitions.empty() && options_.code.empty())
        attempt("NAND reader", [this] { nand_.start(options_.nandPort, options_.partitions); });
    if (!running_)
        throw Error(problems_.empty() ? "Choose at least one connection" : problems_[0]);
}

void Sharing::stop()
{
    mtp_.stop();
    http_.stop();
    ftp_.stop();
    nand_.stop();
    running_ = false;
}

u64 Sharing::bytes() const { return mtp_.traffic.bytes + http_.traffic.bytes + ftp_.traffic.bytes + nand_.traffic.bytes; }
u64 Sharing::files() const { return mtp_.traffic.files + http_.traffic.files + ftp_.traffic.files + nand_.traffic.files; }

std::string Sharing::current() const
{
    const Traffic* const all[] = { &mtp_.traffic, &http_.traffic, &ftp_.traffic, &nand_.traffic };
    for (int i = 0; i < 4; i++)
        if (all[i]->bytes != seen_[i]) {
            seen_[i] = all[i]->bytes;
            latest_ = i;
        }
    return all[latest_]->current();
}

void Sharing::add(const std::string& path)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    received_.push_back(path);
}

std::string Sharing::received()
{
    const std::lock_guard<std::mutex> lock(mutex_);
    if (received_.empty())
        return "";
    const std::string path = received_.front();
    received_.erase(received_.begin());
    return path;
}

std::string Sharing::api(const HttpRequest& request, Socket& socket)
{
    const auto query = [&request](const char* name) {
        const auto value = request.query.find(name);
        return value == request.query.end() ? std::string() : value->second;
    };
    if (request.path == "/api/info")
        return std::string("{\"app\":\"YADT\",\"version\":") + jsonText(APP_VERSION) + ",\"ftp\":" + std::to_string(ftpPort())
            + ",\"nand\":" + std::to_string(nandPort()) + ",\"uploads\":" + (options_.inbox.empty() ? "false" : "true") + "}";

    if (request.path == "/api/yolo" || request.path == "/api/yolo-done") {
        if (options_.yolo.empty())
            throw Error("Choose \"YOLO Dump\" on the console first, and there \"PC\"");
        yoloDone_ = request.path == "/api/yolo-done";
        return options_.yolo;
    }

    if (request.path == "/api/hash") { // To check a large file after getting it in parts.
        const NodePtr node = find(options_.root, query("path"));
        const u64 start = std::strtoull(query("offset").c_str(), nullptr, 10), size = std::strtoull(query("size").c_str(), nullptr, 10);
        if (!node || node->isFolder() || start > node->size() || size > node->size() - start || size > 0x40000000)
            throw Error("There is no such part of a file");
        Sha256 hash;
        const auto reader = partOf(std::make_shared<SharedReader>(node->open()), start, size);
        stream(*reader, size, Job(), [&](const u8* data, std::size_t count) {
            hash.update(data, count);
            if (socket.stopFlag() && *socket.stopFlag())
                throw Cancelled();
        });
        const auto digest = hash.finish();
        return "{\"sha256\":\"" + hex(digest.data(), digest.size()) + "\"}";
    }

    if (request.path == "/api/update" && options_.shareUpdate) {
        const u64 application = std::strtoull(query("app").c_str(), nullptr, 16);
        if (!application)
            throw Error("Which game?");
        // The console's system then sends the update to this computer, and to no other.
        const UpdateInfo update = options_.shareUpdate(application, socket.peer());
        const auto key = updateKey(update.id, update.version);
        std::string json = "{\"port\":55556,\"file\":" + jsonText(updateFileName(update)) + ",\"application\":\"" + titleId(update.application) + "\",\"id\":\""
            + titleId(update.id) + "\",\"version\":" + std::to_string(update.version) + ",\"switch2\":" + (update.switch2 ? "true" : "false")
            + ",\"requiredSystem\":" + std::to_string(update.requiredSystem) + ",\"key\":\"" + hex(key.data(), key.size()) + "\",\"rights\":[";
        for (std::size_t i = 0; i < update.rights.size(); i++)
            json += std::string(i ? "," : "") + "\"" + hex(update.rights[i].data(), 16) + "\"";
        json += "],\"contents\":[";
        for (std::size_t i = 0; i <= update.contents.size(); i++) {
            const auto& content = i < update.contents.size() ? update.contents[i] : update.meta;
            json += std::string(i ? "," : "") + "{\"id\":\"" + hex(content.id.data(), 16) + "\",\"size\":" + std::to_string(content.size) + ",\"type\":"
                + std::to_string(content.type) + "}";
        }
        return json + "]}";
    }

    if (request.path == "/api/upload" && request.method == "PUT") {
        if (options_.inbox.empty())
            throw Error("The console takes no updates now. Turn that on in YADT first");
        const std::string name = safeName(query("name"), true);
        if (name.size() < 5 || name.compare(name.size() - 4, 4, ".nsp"))
            throw Error("Only update files (.nsp)");
        if (!request.length)
            throw Error("The file is empty");
        if (options_.freeSpace && options_.freeSpace() < request.length + 0x4000000)
            throw Error("The SD card has not enough space for this file");
        const std::string path = options_.inbox + "/" + name;
        http_.traffic.busyWith(name);
        try {
            OutputFile out(path + ".part", canHoldLargeFiles(options_.inbox) ? 0 : PieceSize);
            Bytes buffer(0x100000);
            u64 at = 0;
            while (at < request.length) {
                const std::size_t count = std::min<u64>(buffer.size(), request.length - at);
                socket.receive(buffer.data(), count);
                out.write(at, buffer.data(), count);
                at += count;
                http_.traffic.bytes += count;
            }
            out.finish(at);
            if (out.pieces().size() > 1)
                throw Error("This SD card cannot hold files over 4 GiB (FAT32), so this update cannot be stored on it");
            putInPlace(path);
        } catch (...) {
            removeAll(path + ".part");
            for (int i = 0; i < 32; i++) {
                char number[16];
                std::snprintf(number, sizeof(number), ".%02d", i);
                removeAll(path + ".part" + number);
            }
            throw;
        }
        http_.traffic.files++;
        add(path);
        return "{\"stored\":" + jsonText(name) + "}";
    }
    throw Error("Unknown request");
}

} // namespace yadt
