// SPDX-License-Identifier: GPL-3.0-or-later
#include "contents.hpp"

#include "../core/archive.hpp"
#include "../core/log.hpp"
#include "../core/sha256.hpp"
#include "readers.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

namespace yadt::console {

namespace {

struct Storage {
    explicit Storage(NcmStorageId id) { check(ncmOpenContentStorage(&storage, id), "Cannot open the console's content storage"); }
    ~Storage() { ncmContentStorageClose(&storage); }
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;
    NcmContentStorage storage;
};

/// The storage's connection, the same one for everybody who uses it at the same time.
///
/// The service has only a few connections for the whole system. When one app takes them all, the
/// HOME Menu and everything else waits for one for ever.
std::shared_ptr<Storage> openedStorage(NcmStorageId id)
{
    static std::mutex mutex;
    static std::map<NcmStorageId, std::weak_ptr<Storage>> opened;
    const std::lock_guard<std::mutex> lock(mutex);
    auto storage = opened[id].lock();
    if (!storage)
        opened[id] = storage = std::make_shared<Storage>(id);
    return storage;
}

struct Database {
    explicit Database(NcmStorageId id) { check(ncmOpenContentMetaDatabase(&database, id), "Cannot open the console's list of contents"); }
    ~Database() { ncmContentMetaDatabaseClose(&database); }
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    NcmContentMetaDatabase database;
};

class ContentReader : public Reader {
public:
    ContentReader(std::shared_ptr<Storage> storage, const NcmContentId& id, u64 size, bool check = true)
        : storage_(std::move(storage)), id_(id), size_(size), hashed_(check ? 0 : ~0ULL)
    {
    }
    void read(u64 offset, void* data, std::size_t size) override
    {
        const u64 start = offset;
        std::size_t left = size;
        for (u8* p = static_cast<u8*>(data); left;) {
            const std::size_t count = std::min<std::size_t>(left, 0x400000);
            check(ncmContentStorageReadContentIdFile(&storage_->storage, p, count, &id_, offset), "Cannot read the encrypted file");
            p += count;
            offset += count;
            left -= count;
        }
        if (start != hashed_)
            return; // Not read in order, so there is nothing to compare at the end.
        hash_.update(data, size);
        hashed_ += size;
        if (hashed_ == size_ && size) {
            const auto digest = hash_.finish();
            hashed_ = ~0ULL;
            if (std::memcmp(digest.data(), &id_, sizeof(id_)))
                throw Error("The console gave out something that does not match the file's ID, so this would not be a true copy");
        }
    }
private:
    std::shared_ptr<Storage> storage_;
    NcmContentId id_;
    u64 size_, hashed_;
    Sha256 hash_;
};

std::vector<NcmContentMetaKey> titlesIn(Database& database)
{
    std::vector<NcmContentMetaKey> keys(1024);
    s32 total = 0, written = 0;
    while (true) {
        check(ncmContentMetaDatabaseList(&database.database, &total, &written, keys.data(), keys.size(), NcmContentMetaType_Unknown, 0, 0, ~0ULL,
            NcmContentInstallType_Full), "Cannot list the titles");
        if (total <= static_cast<s32>(keys.size()))
            break;
        keys.resize(total);
    }
    keys.resize(written);
    return keys;
}

std::vector<NcmContentInfo> filesIn(Database& database, const NcmContentMetaKey& key)
{
    std::vector<NcmContentInfo> infos;
    for (s32 count = 16; count == 16;) {
        const std::size_t start = infos.size();
        infos.resize(start + 16);
        check(ncmContentMetaDatabaseListContentInfo(&database.database, &count, &infos[start], 16, &key, start), "Cannot list title " + titleId(key.id));
        infos.resize(start + count);
    }
    return infos;
}

u64 sizeOf(const NcmContentInfo& info)
{
    u64 size = 0;
    ncmContentInfoSizeToU64(&info, &size);
    return size;
}

/// Adds a title's files that are not in `known` yet.
void addFiles(Nodes& files, const std::shared_ptr<Storage>& storage, Database& database, const NcmContentMetaKey& key, std::set<std::string>& known)
{
    for (const auto& info : filesIn(database, key)) {
        const std::string id = hex(&info.content_id, sizeof(NcmContentId));
        if (!known.insert(id).second)
            continue;
        const u64 size = sizeOf(info);
        files.push_back(Node::file(id + (info.content_type == NcmContentType_Meta ? ".cnmt.nca" : ".nca"), size,
            [storage, content = info.content_id, size] { return std::make_unique<ContentReader>(storage, content, size); }));
    }
}

} // namespace

Nodes encryptedFiles(NcmStorageId place, const Job& job)
{
    const auto storage = openedStorage(place);
    Database database(place);
    Nodes files;
    std::set<std::string> known; // Titles can share a content.
    for (const auto& key : titlesIn(database)) {
        job.check();
        addFiles(files, storage, database, key, known);
    }
    std::sort(files.begin(), files.end(), [](const NodePtr& a, const NodePtr& b) { return a->name() < b->name(); });
    return files;
}

NodePtr encryptedFile(NcmStorageId place, const NcmContentId& id, u64 size, bool check)
{
    return Node::file(hex(&id, sizeof(id)) + ".nca", size, [place, id, size, check] { return std::make_unique<ContentReader>(openedStorage(place), id, size, check); });
}

std::vector<StoredTitle> storedTitles(NcmStorageId place, const Job& job)
{
    Database database(place);
    std::vector<StoredTitle> titles;
    for (const auto& key : titlesIn(database)) {
        job.check();
        StoredTitle title = { key, 0 };
        for (const auto& info : filesIn(database, key))
            title.size += sizeOf(info);
        titles.push_back(title);
    }
    return titles;
}

NodePtr encryptedGame(const Title& title, const Choice& choice, bool nsp, Job& job)
{
    std::vector<u64> ids;
    if (choice.game)
        ids.push_back(title.id);
    if (choice.update && title.updateVersion)
        ids.push_back(title.id | 0x800);
    if (choice.addOns)
        for (const auto& addOn : title.addOns)
            ids.push_back(addOn.id);
    Nodes titles;
    for (const u64 id : ids) {
        job.check();
        job.say("Opening " + titleId(id));
        try {
            NcmContentMetaKey key = {};
            NcmStorageId found = NcmStorageId_None;
            for (const auto place : { NcmStorageId_GameCard, NcmStorageId_SdCard, NcmStorageId_BuiltInUser }) {
                NcmContentMetaDatabase database;
                if (R_FAILED(ncmOpenContentMetaDatabase(&database, place)))
                    continue;
                NcmContentMetaKey latest = {};
                if (R_SUCCEEDED(ncmContentMetaDatabaseGetLatestContentMetaKey(&database, &latest, id)) && (found == NcmStorageId_None || latest.version > key.version)) {
                    key = latest;
                    found = place;
                }
                ncmContentMetaDatabaseClose(&database);
            }
            if (found == NcmStorageId_None)
                throw Error("It is not on the console");
            Nodes files;
            {
                Database database(found);
                std::set<std::string> known;
                addFiles(files, openedStorage(found), database, key, known);
            }
            if (files.empty())
                throw Error("It has no files on the console");
            // Find out now whether the console allows it, not in the middle of a dump.
            for (const auto& file : files) {
                u8 start[16];
                if (file->size() >= sizeof(start))
                    file->open()->read(0, start, sizeof(start));
            }
            const std::string name = dumpName(title.name, id, key.version);
            titles.push_back(nsp ? nspOf(name + ".nsp", files) : Node::folder(name, files));
        } catch (const Error& error) {
            job.problem(titleId(id) + ": " + error.what());
        }
    }
    if (titles.empty())
        throw Error("The console does not give out the encrypted files of this game. " + (job.problems().empty() ? "" : job.problems()[0])
            + "\n\nIts update may still work with \"Update as NSP\", where the system itself sends the files");
    return Node::folder(dumpName(title.name, title.id, std::max(title.version, title.updateVersion)) + " encrypted", std::move(titles));
}

} // namespace yadt::console
