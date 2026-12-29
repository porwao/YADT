// SPDX-License-Identifier: GPL-3.0-or-later
//
// How consoles share updates, and the idea to take part in it, is from ShareBridge
// (https://github.com/Cristonimus/ShareBridge), Copyright (c) 2026 Cristonimus, MIT License: see
// licenses/ShareBridge.txt.
#include "update.hpp"

#include "archive.hpp"
#include "log.hpp"
#include "output.hpp"
#include "sha256.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace yadt {

namespace {

enum Command : u8 { End = 0, MetaInfo = 1, Content = 2, Ticket = 3, Progress = 4 };

const char* const typeNames[] = { "Meta", "Program", "Data", "Control", "HtmlDocument", "LegalInformation", "DeltaFragment" };

constexpr u64 TicketSize = 0x2c0, CertificateSize = 0x700;
constexpr u8 PatchType = 0x81, Delta = 6;

Bytes message(const char* magic, Command command, const Bytes& payload, u64 size)
{
    Bytes out(magic, magic + 4);
    out.push_back(command);
    out.resize(8);
    appendLe<u64>(out, size);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

bool isSwitch2(const u8* nca) { return !std::memcmp(nca + 0x200, "NHR0", 4); }

std::string name(const ContentId& id) { return hex(id.data(), id.size()); }

/// Receives an update in the order it is read in.
class SharedUpdateReader : public Reader {
public:
    SharedUpdateReader(UpdateInfo update, ConnectUpdate connect, u64 total)
        : update_(std::move(update)), connect_(std::move(connect)), total_(total)
    {
        open();
        for (const auto& id : update_.rights) {
            // Asked before the files, as a console does it, and because the head of the NSP lists it.
            // The system refuses tickets that belong to one account, and ends the session then.
            try {
                const Bytes ticket = ask(Ticket, Bytes(id.begin(), id.end()), 0x10000);
                const u64 size = ticket.size() < 8 ? 0 : getLe<u32>(&ticket[0]), certificate = size ? getLe<u32>(&ticket[4]) : 0;
                if (!size || 8 + size + certificate > ticket.size() || size > TicketSize || certificate > CertificateSize)
                    throw Error("Unexpected ticket");
                tail_.push_back({ name(id) + ".tik", Bytes(&ticket[8], &ticket[8] + size) });
                tail_.push_back({ name(id) + ".cert", Bytes(ticket.data() + 8 + size, ticket.data() + 8 + size + certificate) });
            } catch (const Cancelled&) {
                throw;
            } catch (const Error& error) {
                logLine(update_.name + ": the update is saved without its ticket " + name(id) + ": " + error.what());
                open();
            }
        }
        layOut();
    }

    ~SharedUpdateReader() override
    {
        try {
            if (link_ && !busy())
                link_->socket().send(message("LDRq", End, {}, 0).data(), 16);
        } catch (const std::exception&) {
        }
    }

    void read(u64 offset, void* data, std::size_t size) override
    {
        for (u8* p = static_cast<u8*>(data); size;) {
            const auto part = std::upper_bound(parts_.begin(), parts_.end(), offset, [](u64 at, const Part& part) { return at < part.offset; }) - 1;
            const u64 at = offset - part->offset;
            const std::size_t count = std::min<u64>(size, part->size - at);
            if (part->content < 0) {
                if (part->xml && xml_.empty())
                    makeXml();
                const Bytes& bytes = part->xml ? xml_ : part->bytes;
                std::memcpy(p, &bytes[at], count);
            } else
                readContent(part->content, at, p, count);
            p += count;
            offset += count;
            size -= count;
        }
    }

    static u64 xmlSize(const UpdateInfo& update)
    {
        return updateXml(update, std::vector<std::array<u8, 32>>(update.contents.size() + 1)).size();
    }

    /// The size of the NSP, which must be known before the tickets are.
    static u64 sizeOf(const UpdateInfo& update)
    {
        u64 size = headSize(update) + update.meta.size + xmlSize(update);
        for (const auto& content : update.contents)
            size += content.size;
        return size + update.rights.size() * (TicketSize + CertificateSize);
    }

private:
    struct Part {
        u64 offset, size;
        int content;  ///< In `contents`; -1: `bytes`.
        Bytes bytes;
        bool xml = false;
    };

    static u64 headSize(const UpdateInfo& update)
    {
        const u64 files = update.contents.size() + 2 + 2 * update.rights.size();
        return alignUp(16 + files * (24 + 32 + 10), 0x20);
    }

    bool busy() const { return left_ != 0; }

    void send(Command command, const Bytes& payload)
    {
        const Bytes data = message("LDRq", command, payload, payload.size());
        link_->socket().send(data.data(), data.size());
    }

    u64 receiveHead(Command command)
    {
        u8 head[16];
        link_->socket().receive(head, sizeof(head));
        if (std::memcmp(head, "LDRs", 4) || head[4] != command)
            throw Error("The console's system sent something unexpected");
        return getLe<u64>(head + 8);
    }

    Bytes ask(Command command, const Bytes& payload, u64 limit)
    {
        send(command, payload);
        const u64 size = receiveHead(command);
        if (size > limit)
            throw Error("The console's system sent something unexpected");
        Bytes answer(size);
        if (size)
            link_->socket().receive(answer.data(), size);
        return answer;
    }

    /// Starts a session the way a console does: what identifies the update, its list of files, the
    /// size of everything.
    void open()
    {
        link_.reset();
        left_ = 0;
        current_ = -1;
        link_ = connect_();
        const auto key = updateKey(update_.id, update_.version);
        const Bytes info = ask(MetaInfo, Bytes(key.begin(), key.end()), 0x1000);
        if (info.size() < 53 || std::memcmp(&info[32], update_.meta.id.data(), 16))
            throw Error("The console's system offers another update than the one that was chosen");
        const u64 size = getLe<u32>(&info[48]) | static_cast<u64>(info[52]) << 32;
        if (size != update_.meta.size)
            throw Error("The console's system offers another update than the one that was chosen");
        Bytes payload(update_.meta.id.begin(), update_.meta.id.end());
        appendLe<u64>(payload, 1);
        meta_ = ask(Content, payload, 0x4000000);
        metaHash_ = Sha256::of(meta_.data(), meta_.size());
        if (std::memcmp(metaHash_.data(), update_.meta.id.data(), 16))
            throw Error("The update's list of files arrived damaged");
        u64 total = meta_.size();
        for (const auto& content : update_.contents)
            total += content.size;
        payload.clear();
        appendLe<u64>(payload, total);
        ask(Progress, payload, 0);
    }

    void layOut()
    {
        const std::size_t count = update_.contents.size();
        hashes_.resize(count + 1);
        hashed_.resize(count);
        hashes_[count] = metaHash_;
        struct File { std::string name; u64 size; };
        std::vector<File> files;
        for (const auto& content : update_.contents)
            files.push_back({ name(content.id) + ".nca", content.size });
        files.push_back({ name(update_.meta.id) + ".cnmt.nca", update_.meta.size });
        files.push_back({ name(update_.meta.id) + ".cnmt.xml", xmlSize(update_) });
        for (const auto& file : tail_)
            files.push_back({ file.first, file.second.size() });

        // The size was told before anybody knew whether the ticket comes. The table of names takes
        // up what remains; its size is free.
        u64 content = 0, names = 0;
        for (const auto& file : files) {
            content += file.size;
            names += file.name.size() + 1;
        }
        const u64 head = total_ - content;
        const u64 table = head - 16 - 24 * files.size();
        if (head > total_ || table < names || table > 0x100000)
            throw Error("The update is larger than expected");
        Bytes bytes = { 'P', 'F', 'S', '0' };
        appendLe<u32>(bytes, files.size());
        appendLe<u32>(bytes, table);
        appendLe<u32>(bytes, 0);
        u64 at = 0, nameAt = 0;
        for (const auto& file : files) {
            appendLe<u64>(bytes, at);
            appendLe<u64>(bytes, file.size);
            appendLe<u32>(bytes, nameAt);
            appendLe<u32>(bytes, 0);
            at += file.size;
            nameAt += file.name.size() + 1;
        }
        for (const auto& file : files)
            bytes.insert(bytes.end(), file.name.c_str(), file.name.c_str() + file.name.size() + 1);
        bytes.resize(head);

        u64 offset = 0;
        const auto add = [&](u64 size, int index, Bytes data, bool xml) {
            if (size)
                parts_.push_back({ offset, size, index, std::move(data), xml });
            offset += size;
        };
        add(head, -1, std::move(bytes), false);
        for (std::size_t i = 0; i < count; i++)
            add(update_.contents[i].size, i, {}, false);
        add(meta_.size(), -1, meta_, false);
        add(files[count + 1].size, -1, {}, true);
        for (const auto& file : tail_)
            add(file.second.size(), -1, file.second, false);
    }

    void readContent(int index, u64 offset, u8* data, std::size_t size)
    {
        for (int tries = 0;; tries++) {
            try {
                if (index != current_ || offset < position_)
                    begin(index);
                while (position_ < offset) {
                    skipped_.resize(0x40000);
                    take(skipped_.data(), std::min<u64>(skipped_.size(), offset - position_));
                }
                take(data, size);
                return;
            } catch (const Cancelled&) {
                throw;
            } catch (const Error& error) {
                current_ = -1;
                if (tries == 2 || wrong_)
                    throw;
                logLine(update_.name + ": " + error.what() + "; trying again");
                open();
            }
        }
    }

    void begin(int index)
    {
        // The rest of the file before would come first.
        if (busy())
            open();
        current_ = -1;
        const auto& id = update_.contents[index].id;
        Bytes payload(id.begin(), id.end());
        appendLe<u64>(payload, 0);
        send(Content, payload);
        left_ = receiveHead(Content);
        if (left_ != update_.contents[index].size)
            throw Error("A file of the update has an unexpected size");
        current_ = index;
        position_ = 0;
        hash_ = Sha256();
    }

    void take(u8* data, std::size_t size)
    {
        link_->socket().receive(data, size);
        hash_.update(data, size);
        position_ += size;
        left_ -= size;
        if (left_)
            return;
        const Hash hash = hash_.finish();
        if (std::memcmp(hash.data(), update_.contents[current_].id.data(), 16)) {
            wrong_ = true;
            throw Error("A file of the update arrived damaged: " + name(update_.contents[current_].id));
        }
        hashes_[current_] = hash;
        hashed_[current_] = true;
        current_ = -1; // Reading any of it again means asking again.
    }

    /// Needs the hashes of all files, so those that nobody read are fetched now.
    void makeXml()
    {
        for (int i = 0; i < static_cast<int>(update_.contents.size()); i++) {
            const u64 size = update_.contents[i].size;
            Bytes buffer(hashed_[i] ? 0 : 0x100000);
            for (u64 at = 0; at < size && !hashed_[i]; at += buffer.size())
                readContent(i, at, buffer.data(), std::min<u64>(buffer.size(), size - at));
        }
        const std::string text = updateXml(update_, hashes_);
        xml_.assign(text.begin(), text.end());
    }

    UpdateInfo update_;
    ConnectUpdate connect_;
    std::unique_ptr<UpdateLink> link_;
    std::vector<Part> parts_;
    std::vector<std::pair<std::string, Bytes>> tail_;
    std::array<u8, 32> metaHash_ {};
    std::vector<std::array<u8, 32>> hashes_;
    std::vector<bool> hashed_;
    Bytes meta_, xml_, skipped_;
    int current_ = -1;             ///< The content that is being received.
    u64 position_ = 0, left_ = 0, total_;
    bool wrong_ = false;
    Sha256 hash_;
};

/// The text of the first <tag> in `xml` from `at`.
std::string valueOf(const std::string& xml, const std::string& tag, std::size_t at = 0)
{
    const std::size_t start = xml.find("<" + tag + ">", at), end = start == std::string::npos ? start : xml.find("</" + tag + ">", start);
    return end == std::string::npos ? "" : xml.substr(start + tag.size() + 2, end - start - tag.size() - 2);
}

} // namespace

std::string updateFileName(const UpdateInfo& update)
{
    const std::string game = safeName(update.name, true);
    return (game.empty() ? "Update" : game) + " [" + titleId(update.id) + "][v" + std::to_string(update.version) + "]"
        + (update.switch2 ? "[Switch 2]" : "") + ".nsp";
}

std::array<u8, 16> updateKey(u64 id, u32 version)
{
    std::array<u8, 16> key {};
    putLe<u64>(&key[0], id);
    putLe<u32>(&key[8], version);
    key[12] = PatchType;
    return key;
}

std::string updateXml(const UpdateInfo& update, const std::vector<std::array<u8, 32>>& hashes)
{
    char text[200];
    std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- YADT: from the console's list of contents -->\n<ContentMeta>\n  <Type>Patch</Type>\n";
    std::snprintf(text, sizeof(text), "  <Id>0x%016" PRIx64 "</Id>\n  <Version>%u</Version>\n", update.id, update.version);
    xml += text;
    if (update.requiredSystem)
        xml += "  <RequiredSystemVersion>" + std::to_string(update.requiredSystem) + "</RequiredSystemVersion>\n";
    for (std::size_t i = 0; i <= update.contents.size(); i++) {
        const auto& content = i < update.contents.size() ? update.contents[i] : update.meta;
        xml += "  <Content>\n    <Type>" + std::string(content.type < 7 ? typeNames[content.type] : "Data") + "</Type>\n    <Id>" + name(content.id) + "</Id>\n    <Size>"
            + std::to_string(content.size) + "</Size>\n    <Hash>" + hex(hashes[i].data(), 32) + "</Hash>\n  </Content>\n";
    }
    std::snprintf(text, sizeof(text), "  <OriginalId>0x%016" PRIx64 "</OriginalId>\n</ContentMeta>\n", update.application);
    return xml + text;
}

NodePtr sharedUpdate(const UpdateInfo& all, ConnectUpdate connect)
{
    // Deltas from older versions are never sent.
    UpdateInfo update = all;
    update.contents.erase(std::remove_if(update.contents.begin(), update.contents.end(), [](const UpdateContent& c) { return c.type == Delta; }), update.contents.end());
    const u64 size = SharedUpdateReader::sizeOf(update);
    return Node::file(updateFileName(update), size, [update, connect, size] { return std::make_unique<SharedUpdateReader>(update, connect, size); });
}

// UpdatePackage

UpdatePackage::UpdatePackage(const NodePtr& nsp)
{
    const Nodes nodes = openPfs0(nsp);
    std::string xml;
    std::vector<NodePtr> metas;
    Bytes certificate;
    std::vector<std::pair<ContentId, Bytes>> tickets;
    for (const auto& node : nodes) {
        const std::string& file = node->name();
        const std::size_t dot = std::min(file.find('.'), file.size());
        const Bytes raw = unhex(file.substr(0, dot));
        const std::string extension = file.substr(dot);
        ContentId id {};
        if (raw.size() == 16)
            std::copy(raw.begin(), raw.end(), id.begin());
        if (extension == ".cnmt.nca") {
            metas.push_back(node);
            info_.meta = { id, node->size(), 0 };
        } else if (extension == ".nca" && raw.size() == 16)
            info_.contents.push_back({ id, node->size(), 1 });
        else if (extension == ".cnmt.xml") {
            const Bytes data = node->readAll(0x100000);
            xml.assign(data.begin(), data.end());
        } else if (extension == ".tik" && raw.size() == 16)
            tickets.push_back({ id, node->readAll(0x10000) });
        else if (extension == ".cert")
            certificate = node->readAll(0x10000);
        if (raw.size() == 16 && (extension == ".nca" || extension == ".cnmt.nca")) {
            files_.push_back({ id, node });
            size_ += node->size();
        }
    }
    if (metas.size() != 1)
        throw Error("This is not a single game update. Whole games and add-ons cannot be installed this way");
    const Bytes meta = metas[0]->readAll();
    if (meta.size() < 0x400)
        throw Error("The update file is damaged");
    info_.switch2 = isSwitch2(meta.data());
    metaHash_ = Sha256::of(meta.data(), meta.size());
    if (std::memcmp(metaHash_.data(), info_.meta.id.data(), 16))
        throw Error("The update file is damaged or modified: its list of files does not match its name");

    if (!xml.empty()) {
        if (valueOf(xml, "Type") != "Patch")
            throw Error("This is not a game update. Whole games and add-ons cannot be installed this way");
        info_.id = std::strtoull(valueOf(xml, "Id").c_str(), nullptr, 16);
        info_.version = std::strtoul(valueOf(xml, "Version").c_str(), nullptr, 10);
        info_.requiredSystem = std::strtoul(valueOf(xml, "RequiredSystemVersion").c_str(), nullptr, 10);
        for (std::size_t at = xml.find("<Content>"); at != std::string::npos; at = xml.find("<Content>", at + 1)) {
            const Bytes raw = unhex(valueOf(xml, "Id", at));
            const std::string type = valueOf(xml, "Type", at);
            const u64 size = std::strtoull(valueOf(xml, "Size", at).c_str(), nullptr, 10);
            ContentId id {};
            if (raw.size() == 16)
                std::copy(raw.begin(), raw.end(), id.begin());
            if (type == "DeltaFragment")
                continue; // Never asked for.
            const NodePtr node = file(id);
            if (!node || node->size() != size)
                throw Error("The update file is incomplete: " + name(id) + " is missing");
            for (auto& content : info_.contents)
                for (u8 i = 0; i < 7; i++)
                    if (content.id == id && type == typeNames[i])
                        content.type = i;
        }
    } else {
        // Without that list only the file's name tells which update it is.
        const std::string& file = nsp->name();
        for (std::size_t at = file.find('['); at != std::string::npos; at = file.find('[', at + 1)) {
            const std::string part = file.substr(at + 1, file.find(']', at) == std::string::npos ? 0 : file.find(']', at) - at - 1);
            if (part.size() == 16 && unhex(part).size() == 8)
                info_.id = std::strtoull(part.c_str(), nullptr, 16);
            else if (part.size() > 1 && part[0] == 'v')
                info_.version = std::strtoul(part.c_str() + 1, nullptr, 10);
        }
        if (!info_.id)
            throw Error("The file's name must have the update's ID and version, like \"Game [0100000000001800][v65536].nsp\"");
    }
    if (!(info_.id & 0x800) || info_.id >> 56 == 0 || !info_.version)
        throw Error("This is not a game update. Whole games and add-ons cannot be installed this way");
    info_.application = info_.id & ~0x800ULL;
    info_.name = nsp->name().substr(0, nsp->name().find(" ["));
    for (const auto& ticket : tickets) {
        Bytes data;
        appendLe<u32>(data, ticket.second.size());
        appendLe<u32>(data, certificate.size());
        data.insert(data.end(), ticket.second.begin(), ticket.second.end());
        data.insert(data.end(), certificate.begin(), certificate.end());
        tickets_.push_back({ ticket.first, std::move(data) });
        info_.rights.push_back(ticket.first);
    }
}

NodePtr UpdatePackage::file(const ContentId& id) const
{
    for (const auto& file : files_)
        if (file.first == id)
            return file.second;
    return nullptr;
}

void UpdatePackage::verify(Job& job) const
{
    job.total = size_;
    job.done = 0;
    for (const auto& [id, node] : files_) {
        job.say("Checking " + node->name());
        Sha256 hash;
        stream(*node->open(), node->size(), job, [&](const u8* data, std::size_t size) {
            hash.update(data, size);
            job.done += size;
        });
        if (std::memcmp(hash.finish().data(), id.data(), 16))
            throw Error("The update file is damaged or modified: " + node->name());
    }
}

void UpdatePackage::serve(Socket& socket, Traffic& traffic) const
{
    const auto answer = [&socket](Command command, const Bytes& payload, u64 size) {
        const Bytes data = message("LDRs", command, payload, size);
        socket.send(data.data(), data.size());
    };
    while (true) {
        u8 head[16];
        socket.receive(head, sizeof(head));
        const u64 size = getLe<u64>(head + 8);
        if (std::memcmp(head, "LDRq", 4) || size > 0x10000)
            throw Error("The console's system asked for something unexpected");
        Bytes payload(size);
        if (size)
            socket.receive(payload.data(), size);
        ContentId id {};
        if (size >= 16)
            std::copy(payload.begin(), payload.begin() + 16, id.begin());
        switch (head[4]) {
            case End:
                finished_ = true;
                return;
            case MetaInfo: {
                if (std::memcmp(id.data(), updateKey(info_.id, info_.version).data(), 13))
                    throw Error("The console's system asked for another update");
                Bytes data(metaHash_.begin(), metaHash_.end());
                data.insert(data.end(), info_.meta.id.begin(), info_.meta.id.end());
                appendLe<u64>(data, info_.meta.size); // 5 bytes, then attributes, type and index: 0.
                answer(MetaInfo, data, data.size());
                break;
            }
            case Content: {
                const NodePtr node = file(id);
                if (!node)
                    throw Error("The console's system asked for " + name(id) + ", which the update file does not have");
                answer(Content, {}, node->size());
                sendFile(socket, node, 0, node->size(), traffic);
                break;
            }
            case Ticket: {
                const auto ticket = std::find_if(tickets_.begin(), tickets_.end(), [&id](const auto& t) { return t.first == id; });
                if (ticket == tickets_.end())
                    throw Error("The console's system asked for the ticket " + name(id) + ", which the update file does not have");
                answer(Ticket, ticket->second, ticket->second.size());
                break;
            }
            case Progress: answer(Progress, {}, 0); break;
            default: throw Error("The console's system asked for something unexpected");
        }
    }
}

} // namespace yadt
