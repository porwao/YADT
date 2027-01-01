// SPDX-License-Identifier: GPL-3.0-or-later
//
// How the parts of a game get into the file, and what must be checked before, follows nsd-dump from
// https://github.com/Ben216k/NSD, Copyright (c) 2026 Ben216k, MIT License: see licenses/nsd.txt.
#include "nsd_file.hpp"

#include "../../lib/nsd/lib/nsd.h"
#include "archive.hpp"
#include "disk.hpp"
#include "log.hpp"
#include "output.hpp"

#include <algorithm>
#include <deque>
#include <map>

namespace yadt {

namespace {

/// A file as the library reads it. Its errors are only numbers, so the real one is kept here.
class Source {
public:
    explicit Source(const NodePtr& node) : reader_(node->open()), size_(node->size()) {}
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    NsdSource get() { return { &Source::read, this, size_ }; }
    std::string error;
private:
    static int read(void* self, uint64_t offset, void* out, size_t size)
    {
        auto* source = static_cast<Source*>(self);
        try {
            source->reader_->read(offset, out, size);
            return 0;
        } catch (const std::exception& error) {
            source->error = error.what();
            return 1;
        }
    }
    ReaderPtr reader_;
    u64 size_;
};

NsdId parseId(const std::string& text)
{
    NsdId id = {};
    if (text.size() != 32 || !nsdIdParse(text.c_str(), &id))
        throw Error("Not the ID of a content: " + text);
    return id;
}

std::string idText(const NsdId& id)
{
    char text[33];
    nsdIdText(&id, text);
    return text;
}

/// A content with its parts, ready for the library.
class OpenedItem {
public:
    explicit OpenedItem(const NsdItem& item)
    {
        input.raw_size = item.size;
        item.raw->open()->read(0, input.prefix, std::min<u64>(item.size, NSD_PREFIX_SIZE));
        std::vector<NsdPart> parts = item.open();
        std::sort(parts.begin(), parts.end(), [](const NsdPart& a, const NsdPart& b) { return a.index < b.index; });
        if (parts.empty() || parts.size() > NSD_MAX_SECTIONS)
            throw Error("It has no parts");
        for (const auto& part : parts) {
            NsdSectionInput& section = input.sections[input.section_count++];
            section.index = part.index;
            if (part.romfs) {
                section.kind = NsdKind_RomFs;
                section.image = add(part.romfs);
            } else {
                section.kind = NsdKind_Pfs0;
                section.image = pack(part.files);
                if (part.index == 0)
                    codeInfo = part.codeInfo;
            }
        }
    }
    ~OpenedItem()
    {
        for (auto& builder : builders_)
            nsdPfs0BuilderFree(&builder);
    }
    OpenedItem(const OpenedItem&) = delete;
    OpenedItem& operator=(const OpenedItem&) = delete;

    const NsdSectionInput* part(u32 index) const
    {
        for (u32 i = 0; i < input.section_count; i++)
            if (input.sections[i].index == index)
                return &input.sections[i];
        return nullptr;
    }
    u64 size() const
    {
        u64 size = 0;
        for (u32 i = 0; i < input.section_count; i++)
            size += input.sections[i].image.size;
        return size;
    }
    std::string error() const
    {
        for (const auto& source : sources_)
            if (!source.error.empty())
                return source.error;
        return "";
    }

    NcdInput input = {};
    Bytes codeInfo;

private:
    NsdSource add(const NodePtr& node)
    {
        sources_.emplace_back(node);
        return sources_.back().get();
    }
    NsdSource pack(const Nodes& files)
    {
        if (files.empty())
            throw Error("A part of it has no files");
        std::vector<const char*> names;
        std::vector<NsdSource> sources;
        for (const auto& file : files) {
            if (file->isFolder())
                throw Error("There is a folder where only files belong: " + file->name());
            names_.push_back(file->name());
            names.push_back(names_.back().c_str());
            sources.push_back(add(file));
        }
        builders_.emplace_back();
        if (const int result = nsdPfs0Build(names.data(), sources.data(), names.size(), &builders_.back()))
            throw Error(nsdError(result));
        return builders_.back().source;
    }
    std::deque<std::string> names_; // The library keeps pointers to all of these.
    std::deque<Source> sources_;
    std::deque<NsdPfs0Builder> builders_;
};

struct Entry {
    const NsdItem* item;
    std::string title;
    u64 size = 0;            ///< Of its parts together.
    std::string build;       ///< The build ID of a program.
    Bytes codeInfo;          ///< Of a program: its signature, if the console gave a valid one.
    bool program = false;
    bool hasRomfs = false;
    bool meta = false;
    const Entry* base = nullptr; ///< What it can be stored as a difference to.
};

class Writer {
public:
    Writer(const NsdOptions& options, Job& job) : options_(options), job_(job) {}
    ~Writer()
    {
        for (auto& record : records_)
            nsdRecordFree(&record);
    }

    NsdResult run(const NsdGame& game, const std::string& folder)
    {
        result_.path = folder + "/" + game.fileName;
        bool any = false;
        for (const auto& title : game.titles)
            any |= check(title);
        if (!any)
            throw Error("Nothing of this game can be read");
        if (holes_ && std::none_of(records_.begin(), records_.end(), [](const NsdRecord& record) { return record.type == NsdMeta_Patch; }))
            throw Error("The console only keeps those files of the base game that its update does not replace, so the base game cannot be saved on its own");
        relate();
        makeFolders(folder);
        OutputFile out(result_.path + ".part", canHoldLargeFiles(folder) ? 0 : PieceSize);
        try {
            write(out);
            verify(out);
            result_.split = putInPlace(out, result_.path);
        } catch (...) {
            discard(out);
            throw;
        }
        return result_;
    }

private:
    /// Opens everything of a title once, so that a game that cannot be saved is known before anything
    /// is written. Returns false for a game that the console no longer has whole.
    bool check(const NsdTitle& title)
    {
        job_.check();
        job_.say("Checking " + title.label);
        NsdRecord record = {};
        Entry meta = entry(title, title.meta, [&](const OpenedItem& opened) {
            const Bytes raw = title.meta.raw->readAll(0x4000000);
            const Hash hash = Sha256::of(raw.data(), raw.size());
            if (hex(hash.data(), 16) != title.meta.id)
                throw Error("This is not an original installation. A homebrew installer made it from another dump and may have changed it");
            if (const int result = nsdRecordRead(&opened.input.sections[0].image, &record))
                throw Error(std::string("Its list of contents: ") + nsdError(result));
        });
        meta.meta = true;
        record.meta = parseId(title.meta.id);
        std::map<std::string, Entry> entries;
        try {
            for (u32 i = 0; i < record.count; i++) {
                const NsdContent& content = record.contents[i];
                if (content.type == NsdContent_DeltaFragment)
                    continue; // Only for installing.
                const std::string id = idText(content.id);
                const auto item = std::find_if(title.items.begin(), title.items.end(), [&id](const NsdItem& item) { return item.id == id; });
                if (item == title.items.end())
                    throw Error(title.label + ": the console does not have its file " + id);
                Entry found = entry(title, *item, [&](OpenedItem& opened) { checkParts(record, content, opened); });
                entries.emplace(id, std::move(found));
            }
        } catch (const Holes&) {
            nsdRecordFree(&record);
            result_.notes.push_back("The " + title.label + " is left out: the console only keeps what its update does not replace. The update is there whole.");
            holes_ = true;
            return false;
        } catch (...) {
            nsdRecordFree(&record);
            throw;
        }
        for (const auto& found : entries)
            if (found.second.program && found.second.codeInfo.empty())
                result_.notes.push_back("The console gave no valid signature for the code of the " + found.second.item->label
                    + ". The file is complete without it, but a tool that installs NSDs can ask for it.");
        records_.push_back(record);
        entries_.emplace(title.meta.id, std::move(meta));
        entries_.insert(entries.begin(), entries.end());
        return true;
    }

    /// The base game of something downloaded together with its update.
    struct Holes : Error {
        Holes() : Error("holes") {}
    };

    Entry entry(const NsdTitle& title, const NsdItem& item, const std::function<void(OpenedItem&)>& look)
    {
        job_.check();
        lastBuild_.clear();
        lastCodeInfo_.clear();
        lastIsProgram_ = false;
        Entry entry;
        entry.item = &item;
        entry.title = title.label;
        try {
            OpenedItem opened(item);
            look(opened);
            entry.size = opened.size();
            const NsdSectionInput* data = opened.part(1);
            entry.hasRomfs = data && data->kind == NsdKind_RomFs;
            entry.build = std::move(lastBuild_);
            entry.codeInfo = std::move(lastCodeInfo_);
            entry.program = lastIsProgram_;
        } catch (const Cancelled&) {
            throw;
        } catch (const Holes&) {
            throw;
        } catch (const Error& error) {
            throw Error(item.label + ": " + error.what(), error.code);
        }
        return entry;
    }

    void checkParts(const NsdRecord& record, const NsdContent& content, const OpenedItem& opened)
    {
        for (u32 i = 0; i < opened.input.section_count; i++) {
            const NsdSectionInput& part = opened.input.sections[i];
            if (part.kind != NsdKind_RomFs)
                continue;
            const int result = nsdRomFsCheck(&part.image);
            if (result == NSD_DAMAGED && record.type == NsdMeta_Application)
                throw Holes();
            if (result)
                throw Error("Its data is not whole: " + (opened.error().empty() ? nsdError(result) : opened.error()));
        }
        // A content is at least as large as its parts and their hashes, 32 bytes for each 16 KiB. Much
        // more means that the console did not say that there is another part.
        constexpr u64 MostLeftOver = 0x80000;
        const u64 known = opened.size() + opened.size() / 512;
        if ((record.type == NsdMeta_Application || record.type == NsdMeta_AddOnContent) && content.size > known + MostLeftOver)
            throw Error(sizeText(content.size - known) + " of it were not found");
        if (content.type != NsdContent_Program)
            return;
        const NsdSectionInput* code = opened.part(0);
        if (!code || code->kind != NsdKind_Pfs0)
            throw Error("It has no program files");
        lastIsProgram_ = true;
        lastBuild_ = buildOf(code->image);
        lastCodeInfo_ = signatureOf(code->image, opened.codeInfo);
    }

    /// What the console says about a program's signature, in the one form that every tool writes. Empty
    /// if it is not signed with the key in these program files.
    static Bytes signatureOf(const NsdSource& exefs, Bytes info)
    {
        constexpr std::size_t Short = 0x100, Hash = 0x180, Signed = 0x1a0; // A Switch 1 program has the short one.
        if (info.size() != NSD_CODE_INFO_SIZE)
            return {};
        std::fill(info.begin() + Signed + 1, info.end(), 0);
        if (!nsdCodeInfoCheck(&exefs, info.data()))
            return info;
        std::fill(info.begin() + Short, info.begin() + Hash, 0);
        return nsdCodeInfoCheck(&exefs, info.data()) ? Bytes() : info;
    }

    static std::string buildOf(const NsdSource& exefs)
    {
        NsdPfs0 files;
        std::string build;
        if (nsdPfs0Open(&exefs, &files))
            return build;
        for (u32 i = 0; i < files.count; i++) {
            u8 id[0x20];
            if (!std::strcmp(files.files[i].name, "main") && files.files[i].size >= 0x60 && !nsdRead(&exefs, files.files[i].offset + 0x40, id, sizeof(id)))
                build = hex(id, sizeof(id));
        }
        nsdPfs0Free(&files);
        return build;
    }

    /// Finds the order in the file, and which contents are stored as the difference to another.
    void relate()
    {
        std::vector<NsdId> ids;
        for (const auto& entry : entries_)
            ids.push_back(parseId(entry.first));
        nsdFileOrder(records_.data(), records_.size(), ids.data(), ids.size());
        for (const auto& id : ids)
            order_.push_back(&entries_.at(idText(id)));
        for (const auto& record : records_)
            for (u32 i = 0; i < record.count; i++) {
                const NsdContent& content = record.contents[i];
                const auto found = entries_.find(idText(content.id));
                const NsdContent* base = nsdBaseOf(records_.data(), records_.size(), &record, &content);
                if (found == entries_.end() || !base || !std::memcmp(&base->id, &content.id, sizeof(base->id)))
                    continue;
                Entry& update = found->second;
                update.base = &entries_.at(idText(base->id));
                if (content.type != NsdContent_Program)
                    continue;
                if (update.base->hasRomfs && !update.hasRomfs)
                    throw Error(update.item->label + ": the console did not give out its data (romfs)");
                // Both go by the same ID, and the console could give out the wrong one without an error.
                if (!update.build.empty() && update.build == update.base->build)
                    throw Error("The console gave out the same program files for game and update");
            }
        for (const auto* entry : order_)
            job_.total += entry->size * (entry->base ? 2 : 1); // Comparing with the base, and writing.
        job_.filesTotal = order_.size();
        job_.toCheck = options_.verify ? job_.total.load() : 0;
    }

    struct Meter {
        Job& job;
        const NsdWriter& writer;
        u64 start, size;
        bool compares;
        static bool run(void* self, uint64_t done, uint64_t total)
        {
            auto* meter = static_cast<Meter*>(self);
            const double part = total ? static_cast<double>(done) / total : 1;
            u64 at = static_cast<u64>(part * meter->size);
            if (meter->compares && !meter->writer.matching)
                at += meter->size;
            meter->job.done = std::max<u64>(meter->job.done, meter->start + at);
            return !meter->job.cancel;
        }
    };

    struct Sink {
        OutputFile& out;
        std::string error;
        u64 size = 0;
        static int write(void* self, uint64_t offset, const void* data, size_t size)
        {
            auto* sink = static_cast<Sink*>(self);
            try {
                sink->out.write(offset, data, size);
                sink->size = std::max<u64>(sink->size, offset + size);
                return 0;
            } catch (const std::exception& error) {
                sink->error = error.what();
                return 1;
            }
        }
    };

    void write(OutputFile& out)
    {
        std::vector<std::string> names;
        for (const auto* entry : order_)
            names.push_back(entry->item->id + (entry->meta ? ".cnmt.ncd" : ".ncd"));
        for (const auto* entry : order_)
            if (!entry->codeInfo.empty())
                names.push_back(entry->item->id + ".codeinfo");
        std::vector<const char*> pointers;
        for (const auto& name : names)
            pointers.push_back(name.c_str());

        Sink sink = { out, "", 0 };
        const std::unique_ptr<NsdWriter, void (*)(NsdWriter*)> writer(new NsdWriter(), [](NsdWriter* writer) {
            nsdWriterFree(writer);
            delete writer;
        });
        const auto must = [&](int result, const OpenedItem* item = nullptr, const OpenedItem* base = nullptr) {
            if (!result)
                return;
            job_.check();
            for (const std::string& error : { sink.error, item ? item->error() : "", base ? base->error() : "" })
                if (!error.empty())
                    throw Error(error);
            throw Error(result == NSD_MEMORY ? "The console has too little memory free for this. Start kaiHEN through a game, not through the album" : nsdError(result));
        };
        must(nsdWriterOpen(writer.get(), { &Sink::write, &sink }, pointers.data(), pointers.size(), NSD_DEFAULT_EXPONENT, NSD_DEFAULT_LEVEL, options_.threads));
        for (std::size_t i = 0; i < order_.size(); i++) {
            job_.check();
            const Entry& entry = *order_[i];
            job_.say(entry.item->label);
            OpenedItem opened(*entry.item);
            std::unique_ptr<OpenedItem> base;
            if (entry.base)
                base = std::make_unique<OpenedItem>(*entry.base->item);
            u32 later = 0;
            for (std::size_t k = i + 1; k < order_.size(); k++)
                later += order_[k]->base == &entry;
            for (u32 k = 0; k < opened.input.section_count; k++) {
                NsdSectionInput& part = opened.input.sections[k];
                if (part.kind != NsdKind_RomFs)
                    continue;
                part.later_patches = later;
                const NsdSectionInput* of = base ? base->part(part.index) : nullptr;
                if (!of || of->kind != NsdKind_RomFs)
                    continue;
                part.kind = NsdKind_Patch;
                part.later_patches = 0;
                part.base_id = parseId(entry.base->item->id);
                part.base_index = part.index;
                part.base = of->image;
            }
            const u64 start = job_.done;
            Meter meter = { job_, *writer, start, entry.size, entry.base != nullptr };
            writer->progress = &Meter::run;
            writer->progress_ctx = &meter;
            must(nsdWriterAdd(writer.get(), &opened.input), &opened, base.get());
            job_.done = start + entry.size * (entry.base ? 2 : 1);
            job_.filesDone++;
        }
        for (const auto* entry : order_)
            if (!entry->codeInfo.empty())
                must(nsdWriterAddCodeInfo(writer.get(), entry->codeInfo.data()));
        must(nsdWriterClose(writer.get()));
        result_.size = sink.size;
        out.finish(sink.size);
    }

    /// Opening the file checks that it is complete. `verify` reads all of it.
    void verify(const OutputFile& out)
    {
        job_.say("Checking the file");
        const auto image = std::make_shared<Image>();
        for (const auto& piece : out.pieces())
            image->file(diskNode("piece", piece));
        Source source(Image::node("nsd", image));
        Nsd nsd;
        char problem[256] = "";
        if (nsdOpen(&nsd, source.get(), problem))
            throw Error("The file on the SD card is not right: " + (source.error.empty() ? std::string(problem) : source.error));
        const std::unique_ptr<Nsd, void (*)(Nsd*)> close(&nsd, nsdClose);
        for (u32 i = 0; i < nsd.record_count; i++) {
            char* text = nullptr;
            if (nsdRecordText(&nsd, &nsd.records[i], &text))
                continue;
            const Hash hash = Sha256::of(text, std::strlen(text));
            std::free(text);
            logLine("NSD dump hash of " + titleId(nsd.records[i].id) + " v" + std::to_string(nsd.records[i].version) + ": " + hex(hash.data(), hash.size()));
        }
        checkAddOns(nsd);
        for (u32 i = 0; i < nsd.count; i++)
            if (nsd.entries[i].has_code_info && nsdCodeInfoCheck(&nsd.entries[i].ncd.sections[0].image, nsd.entries[i].code_info))
                throw Error("The SD card returned a different signature than was written");
        for (u32 i = 0; options_.verify && i < nsd.count; i++)
            for (u32 k = 0; k < nsd.entries[i].ncd.section_count; k++) {
                const NcdSection& part = nsd.entries[i].ncd.sections[k];
                Sha256 sha;
                Bytes buffer(0x100000);
                for (u64 at = 0; at < part.image.size; at += buffer.size()) {
                    job_.check();
                    const std::size_t size = std::min<u64>(buffer.size(), part.image.size - at);
                    if (const int result = nsdRead(&part.image, at, buffer.data(), size))
                        throw Error(std::string("The SD card cannot be read back: ") + (source.error.empty() ? nsdError(result) : source.error));
                    sha.update(buffer.data(), size);
                    job_.checked += size;
                }
                const Hash hash = sha.finish();
                if (std::memcmp(hash.data(), part.sha256, hash.size()))
                    throw Error("The SD card returned different data than was written");
            }
        job_.checked = job_.toCheck.load();
    }

    /// The console gives out an add-on without its update, and no error, when it could not join them.
    static void checkAddOns(const Nsd& nsd)
    {
        constexpr u64 NoChanges = 66048; // The size of an update's file that changes nothing.
        for (u32 i = 0; i < nsd.record_count; i++) {
            const NsdRecord& record = nsd.records[i];
            for (u32 k = 0; record.type == NsdMeta_DataPatch && k < record.count; k++) {
                const NsdContent* base = nsdBaseOf(nsd.records, nsd.record_count, &record, &record.contents[k]);
                const NsdEntry *after = nsdFind(&nsd, &record.contents[k].id), *before = base ? nsdFind(&nsd, &base->id) : nullptr;
                if (after && before && record.contents[k].size != NoChanges && !std::memcmp(after->ncd.sections[0].sha256, before->ncd.sections[0].sha256, 32))
                    throw Error("The console gave out DLC " + titleId(record.base_id) + " without its update");
            }
        }
    }

    const NsdOptions options_;
    Job& job_;
    NsdResult result_;
    std::vector<NsdRecord> records_;
    std::map<std::string, Entry> entries_; ///< By ID. Several titles can list the same file.
    std::vector<const Entry*> order_;
    std::string lastBuild_; ///< These three are of the content that was looked at last.
    Bytes lastCodeInfo_;
    bool lastIsProgram_ = false;
    bool holes_ = false;
};

} // namespace

NsdResult writeNsd(const NsdGame& game, const std::string& folder, const NsdOptions& options, Job& job) { return Writer(options, job).run(game, folder); }

std::string nsdName(const std::string& name, u64 program, const std::string& displayVersion)
{
    const std::string safe = safeName(name, true), version = safeName(displayVersion, true);
    return (safe.empty() ? "" : safe + " ") + "[" + titleId(program) + "][v" + (version.empty() ? "0" : version) + "].nsd";
}

bool hasModFiles(const NodePtr& romfs)
{
    Source source(romfs);
    const NsdSource image = source.get();
    u64 header[10], end = 0; // From the second number on, the offset and size of each table.
    const auto each = [](void* end, const char*, uint64_t offset, uint64_t size) -> int {
        if (size)
            *static_cast<u64*>(end) = std::max<u64>(*static_cast<u64*>(end), offset + size);
        return NSD_OK;
    };
    if (nsdRomFsCheck(&image) || nsdRead(&image, 0, header, sizeof(header)) || nsdRomFsEach(&image, each, &end))
        return false;
    bool own = end <= header[1] && header[7] + header[8] == image.size;
    for (int i = 1; i < 7; i += 2)
        own &= header[i] + header[i + 1] == header[i + 2];
    return !own;
}

Bytes buildRomfs(const NodePtr& folder)
{
    std::deque<std::string> paths;
    std::deque<Bytes> contents;
    std::vector<NsdTreeEntry> entries;
    const std::function<void(const NodePtr&, const std::string&)> add = [&](const NodePtr& node, const std::string& path) {
        for (const auto& child : node->children()) {
            paths.push_back(path + "/" + child->name());
            const std::string& own = paths.back();
            if (child->isFolder()) {
                entries.push_back({ own.c_str(), nullptr, 0, true });
                add(child, own);
                continue;
            }
            contents.push_back(child->readAll(0x20000000));
            entries.push_back({ own.c_str(), contents.back().data(), contents.back().size(), false });
        }
    };
    add(folder, "");
    u8* image = nullptr;
    u64 size = 0;
    if (const int result = nsdRomFsBuild(entries.data(), entries.size(), &image, &size))
        throw Error(nsdError(result));
    const std::unique_ptr<u8, void (*)(void*)> keep(image, std::free);
    return Bytes(image, image + size);
}

} // namespace yadt
