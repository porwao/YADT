// SPDX-License-Identifier: GPL-3.0-or-later
#include "output.hpp"

#include "archive.hpp"
#include "log.hpp"

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace yadt {

static constexpr std::size_t ChunkSize = 0x400000;
/// The longest path that the console's file functions take, with the "sdmc:" in front.
static constexpr std::size_t MaxPath = 0x300;

static std::string reason(int error)
{
    switch (error) {
        case ENOSPC: return "the SD card is full";
        case EFBIG: return "the file is too large for this SD card";
        case ENAMETOOLONG: return "the name is too long";
        case EROFS: return "the SD card is write-protected";
        case EIO: return "the SD card reports an error";
    }
    return std::strerror(error);
}

[[noreturn]] static void fail(const std::string& what, const std::string& path)
{
    const int error = errno;
    throw Error(what + " " + path + ": " + reason(error));
}

bool canHoldLargeFiles(const std::string& folder)
{
    const std::string path = folder + "/yadt-test.tmp";
    const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file < 0)
        return true; // The real file will tell what is wrong.
    const bool ok = !ftruncate(file, 0x100000001LL);
    close(file);
    unlink(path.c_str());
    return ok;
}

void makeFolders(const std::string& path)
{
    for (std::size_t at = path.find('/', 1); ; at = path.find('/', at + 1)) {
        const std::string part = path.substr(0, at);
        struct stat info;
        if (!part.empty() && part.back() != ':' && stat(part.c_str(), &info) && mkdir(part.c_str(), 0755) && errno != EEXIST)
            fail("Cannot create", part);
        if (at == std::string::npos)
            break;
    }
}

void removeAll(const std::string& path)
{
    struct stat info;
    if (lstat(path.c_str(), &info))
        return;
    if (S_ISDIR(info.st_mode)) {
        // First the whole list: deleting while listing makes some file systems skip entries.
        std::vector<std::string> names;
        if (DIR* dir = opendir(path.c_str())) {
            while (const dirent* entry = readdir(dir))
                if (std::strcmp(entry->d_name, ".") && std::strcmp(entry->d_name, ".."))
                    names.push_back(entry->d_name);
            closedir(dir);
        }
        for (const auto& name : names)
            removeAll(path + "/" + name);
        rmdir(path.c_str());
    } else
        unlink(path.c_str());
}

// OutputFile

OutputFile::OutputFile(std::string path, u64 pieceSize) : path_(std::move(path)), pieceSize_(pieceSize)
{
    openPiece(0);
}

OutputFile::~OutputFile()
{
    if (file_ >= 0)
        ::close(file_);
}

std::string OutputFile::piecePath(u64 index) const
{
    if (!pieceSize_)
        return path_;
    char number[24];
    std::snprintf(number, sizeof(number), ".%02llu", static_cast<unsigned long long>(index));
    return path_ + number;
}

void OutputFile::openPiece(u64 index)
{
    closePiece();
    const std::string path = piecePath(index);
    if (path.size() > MaxPath)
        throw Error("The path is too long: " + path);
    // Pieces that are skipped for now are made as well: older ones may lie there.
    for (; count_ < index; count_++) {
        const std::string skipped = piecePath(count_);
        const int file = open(skipped.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (file < 0 || ::close(file))
            fail("Cannot create", skipped);
    }
    file_ = open(path.c_str(), index < count_ ? O_WRONLY : O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file_ < 0)
        fail("Cannot create", path);
    piece_ = index;
    count_ = std::max(count_, index + 1);
}

void OutputFile::close() { closePiece(); }

void OutputFile::closePiece()
{
    if (file_ < 0)
        return;
    const int file = file_;
    file_ = -1;
    if (::close(file))
        fail("Cannot write", piecePath(piece_));
}

void OutputFile::write(u64 offset, const void* data, std::size_t size)
{
    const u8* p = static_cast<const u8*>(data);
    while (size) {
        const u64 index = pieceSize_ ? offset / pieceSize_ : 0;
        const u64 at = pieceSize_ ? offset % pieceSize_ : offset;
        if (file_ < 0 || index != piece_)
            openPiece(index);
        const std::size_t part = pieceSize_ ? std::min<u64>(size, pieceSize_ - at) : size;
        if (lseek(file_, static_cast<off_t>(at), SEEK_SET) < 0)
            fail("Cannot write", piecePath(piece_));
        for (std::size_t done = 0; done < part;) {
            const ssize_t count = ::write(file_, p + done, part - done);
            if (count <= 0) {
                if (!count)
                    errno = ENOSPC;
                fail("Cannot write", piecePath(piece_));
            }
            done += count;
        }
        p += part;
        offset += part;
        size -= part;
    }
}

void OutputFile::finish(u64 size)
{
    struct stat whole;
    if (count_ == 1 && file_ >= 0 && !fstat(file_, &whole) && static_cast<u64>(whole.st_size) == size && (!pieceSize_ || size <= pieceSize_)) {
        closePiece(); // By far the most files. Looking them up again by name would take as long as creating them.
        return;
    }
    closePiece();
    const u64 needed = pieceSize_ ? std::max<u64>(1, alignUp(size, pieceSize_) / pieceSize_) : 1;
    for (u64 i = needed; i < count_; i++)
        unlink(piecePath(i).c_str());
    count_ = std::min(count_, needed);
    for (u64 i = 0; i < needed; i++) {
        const std::string path = piecePath(i);
        const u64 expected = pieceSize_ ? std::min(pieceSize_, size - i * pieceSize_) : size;
        struct stat info;
        if (stat(path.c_str(), &info))
            fail("Not on the SD card after writing:", path);
        if (static_cast<u64>(info.st_size) > expected) {
            if (truncate(path.c_str(), static_cast<off_t>(expected)))
                fail("Cannot shorten", path);
        } else if (static_cast<u64>(info.st_size) < expected)
            throw Error("Incomplete on the SD card: " + path);
    }
}

std::vector<std::string> OutputFile::pieces() const
{
    std::vector<std::string> paths;
    for (u64 i = 0; i < count_; i++)
        paths.push_back(piecePath(i));
    return paths;
}

// Streaming

namespace {

struct FreeDeleter {
    void operator()(u8* p) const { std::free(p); }
};
/// Aligned to pages: the console can pass such a buffer on without copying it.
using Buffer = std::unique_ptr<u8, FreeDeleter>;

Buffer makeBuffer()
{
    Buffer buffer(static_cast<u8*>(aligned_alloc(0x1000, ChunkSize)));
    if (!buffer)
        throw Error("Out of memory");
    return buffer;
}

/// Hands chunks from the reading thread to the writing one.
class Pipe {
public:
    Pipe()
    {
        for (int i = 0; i < 3; i++)
            free_.push_back(makeBuffer());
    }

    void run(Reader& reader, u64 size, const Job& job, const std::function<void(const u8*, std::size_t)>& sink)
    {
        std::thread producer([&] { produce(reader, size); });
        try {
            for (u64 left = size; left;) {
                std::unique_lock<std::mutex> lock(mutex_);
                changed_.wait(lock, [this] { return !full_.empty() || error_; });
                if (full_.empty())
                    std::rethrow_exception(error_);
                auto chunk = std::move(full_.front());
                full_.pop_front();
                lock.unlock();
                job.check();
                sink(chunk.first.get(), chunk.second);
                left -= chunk.second;
                lock.lock();
                free_.push_back(std::move(chunk.first));
                changed_.notify_all();
            }
        } catch (...) {
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                stop_ = true;
            }
            changed_.notify_all();
            producer.join();
            throw;
        }
        producer.join();
    }

private:
    void produce(Reader& reader, u64 size)
    {
        try {
            for (u64 at = 0; at < size;) {
                std::unique_lock<std::mutex> lock(mutex_);
                changed_.wait(lock, [this] { return !free_.empty() || stop_; });
                if (stop_)
                    return;
                Buffer buffer = std::move(free_.front());
                free_.pop_front();
                lock.unlock();
                const std::size_t count = std::min<u64>(ChunkSize, size - at);
                reader.read(at, buffer.get(), count);
                at += count;
                lock.lock();
                full_.emplace_back(std::move(buffer), count);
                changed_.notify_all();
            }
        } catch (...) {
            const std::lock_guard<std::mutex> lock(mutex_);
            error_ = std::current_exception();
            changed_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Buffer> free_;
    std::deque<std::pair<Buffer, std::size_t>> full_;
    std::exception_ptr error_;
    bool stop_ = false;
};

} // namespace

void stream(Reader& reader, u64 size, const Job& job, const std::function<void(const u8*, std::size_t)>& sink)
{
    job.check();
    if (!size)
        return;
    if (size <= ChunkSize) {
        static thread_local Buffer buffer;
        if (!buffer)
            buffer = makeBuffer();
        reader.read(0, buffer.get(), size);
        sink(buffer.get(), size);
        return;
    }
    Pipe().run(reader, size, job, sink);
}

// Copying

namespace {

class Copier {
public:
    Copier(const CopyOptions& options, Job& job, bool split) : options_(options), job_(job), split_(split) {}

    void copy(const NodePtr& node, const std::string& path, const std::string& shown)
    {
        job_.check();
        if (node->isFolder())
            copyFolder(node, path, shown);
        else
            copyFile(node, path, shown);
    }

    CopyResult result;
    std::string checksums, renamed;

private:
    void copyFolder(const NodePtr& node, const std::string& path, const std::string& shown)
    {
        if (mkdir(path.c_str(), 0755) && errno != EEXIST)
            fail("Cannot create", path);
        Nodes children;
        try {
            children = node->children();
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) {
            job_.problem((shown.empty() ? node->name() : shown) + ": " + error.what());
            return;
        }
        for (const auto& child : children) {
            const std::string name = escapeName(child->name());
            const std::string inside = shown.empty() ? child->name() : shown + "/" + child->name();
            if (name != child->name()) {
                result.renamed++;
                renamed += (escapedFolder_.empty() ? "" : escapedFolder_ + "/") + name + "\t" + inside + "\n";
            }
            const std::string before = escapedFolder_;
            escapedFolder_ += (escapedFolder_.empty() ? "" : "/") + name;
            copy(child, path + "/" + name, inside);
            escapedFolder_ = before;
        }
    }

    void copyFile(const NodePtr& node, const std::string& path, const std::string& shown)
    {
        job_.say(shown.empty() ? node->name() : shown);
        const u64 before = job_.done;
        ReaderPtr reader;
        std::unique_ptr<OutputFile> out;
        bool reading = true; // An error in reading spoils this file, one in writing the whole dump.
        try {
            reader = node->open();
            Sha256 sha;
            const bool pieces = split_ && node->size() > 0xffffffff;
            reading = false;
            out = std::make_unique<OutputFile>(path, pieces ? PieceSize : 0);
            u64 at = 0;
            reading = true;
            stream(*reader, node->size(), job_, [&](const u8* data, std::size_t size) {
                reading = false;
                if (options_.checksums || options_.verify)
                    sha.update(data, size);
                out->write(at, data, size);
                at += size;
                job_.done += size;
                reading = true;
            });
            reading = false;
            out->finish(node->size());
            const Hash hash = sha.finish();
            if (options_.verify)
                verify(*out, hash, shown);
            if (options_.checksums)
                checksums += hex(hash.data(), hash.size()) + "  " + (escapedFolder_.empty() ? shown : escapedFolder_) + "\n";
            result.files++;
            result.bytes += node->size();
            result.split |= pieces;
        } catch (const Cancelled&) {
            throw;
        } catch (const Error& error) {
            if (!reading)
                throw;
            job_.problem((shown.empty() ? node->name() : shown) + ": " + error.what());
            if (out)
                for (const auto& piece : out->pieces())
                    unlink(piece.c_str());
            job_.done = before + node->size();
        }
        if (options_.verify)
            job_.checked = job_.done.load();
        job_.filesDone++;
    }

    void verify(const OutputFile& out, const Hash& expected, const std::string& shown)
    {
        job_.say("Checking " + shown);
        Sha256 sha;
        const Buffer buffer = makeBuffer();
        for (const auto& path : out.pieces()) {
            const int file = open(path.c_str(), O_RDONLY);
            if (file < 0)
                fail("Cannot read back", path);
            ssize_t count;
            while ((count = read(file, buffer.get(), ChunkSize)) > 0 && !job_.cancel) {
                sha.update(buffer.get(), count);
                job_.checked += count;
            }
            close(file);
            job_.check();
            if (count < 0)
                fail("Cannot read back", path);
        }
        if (sha.finish() != expected)
            throw Error("The SD card returned different data than was written: " + shown);
    }

    const CopyOptions& options_;
    Job& job_;
    bool split_;
    std::string escapedFolder_;
};

void writeText(const std::string& path, const std::string& text)
{
    OutputFile file(path, 0);
    file.write(0, text.data(), text.size());
    file.finish(text.size());
}

bool hasLargeFile(const NodePtr& node)
{
    if (!node->isFolder())
        return node->size() > 0xffffffff;
    try {
        for (const auto& child : node->children())
            if (hasLargeFile(child))
                return true;
    } catch (const Error&) {
    }
    return false;
}

} // namespace

void putInPlace(const std::string& path)
{
    const std::string part = path + ".part";
    removeAll(path);
    if (rename(part.c_str(), path.c_str()))
        fail("Cannot rename", part);
    struct stat info;
    if (stat(path.c_str(), &info))
        fail("Not on the SD card after writing:", path);
}

bool putInPlace(const OutputFile& out, const std::string& path)
{
    const auto pieces = out.pieces();
    removeAll(path);
    for (u64 i = 0; i < pieces.size(); i++) {
        char number[24] = "";
        if (pieces.size() > 1)
            std::snprintf(number, sizeof(number), ".%02llu", static_cast<unsigned long long>(i));
        removeAll(path + number);
        if (rename(pieces[i].c_str(), (path + number).c_str()))
            fail("Cannot rename", pieces[i]);
        struct stat info;
        if (stat((path + number).c_str(), &info))
            fail("Not on the SD card after writing:", path + number);
    }
    return pieces.size() > 1;
}

void discard(OutputFile& out)
{
    try {
        out.close();
    } catch (const Error&) { // It gets deleted anyway.
    }
    for (const auto& piece : out.pieces())
        removeAll(piece);
}

/// Whether there is any file in a folder.
static bool hasFile(const NodePtr& node, const Job& job)
{
    job.check();
    if (!node->isFolder())
        return true;
    try {
        for (const auto& child : node->children())
            if (hasFile(child, job))
                return true;
    } catch (const Cancelled&) {
        throw;
    } catch (const Error&) { // Told already when it was listed.
    }
    return false;
}

static NodePtr packed(const NodePtr& folder, Job& job)
{
    job.say("Listing the files");
    const auto before = job.problems().size();
    const NodePtr light = sparing(folder);
    light->children(); // If not even this works, there is nothing to pack.
    const NodePtr tar = tarOf(folder->name() + ".tar", light, folder->name(), &job.cancel, [&job](const std::string& text) { job.problem(text); });
    if (job.problems().size() > before && !hasFile(light, job))
        throw Error("Nothing could be read. " + job.problems().back());
    return tar;
}

CopyResult copyTo(const NodePtr& given, const std::string& folder, const CopyOptions& options, Job& job)
{
    makeFolders(folder);
    const auto problemsBefore = job.problems().size();
    const NodePtr node = options.tar && given->isFolder() ? packed(given, job) : given;
    job.say("Counting files");
    std::vector<std::string> unreadable; // Reported again when copying.
    const TreeSize size = measure(node, &job.cancel, &unreadable, [&job](const TreeSize& soFar) { job.say("Counting files: " + std::to_string(soFar.files)); });
    job.total = size.bytes;
    job.filesTotal = size.files;
    job.toCheck = options.verify ? size.bytes : 0;
    if (options.freeSpace) {
        // Each file takes whole clusters of the card.
        const u64 needed = size.bytes + (size.files + size.folders) * 0x8000, free = options.freeSpace(folder);
        if (needed > free)
            throw Error("Not enough space on the SD card: this needs about " + sizeText(needed) + ", but only " + sizeText(free) + " are free");
    }
    const bool split = options.splitLarge >= 0 ? options.splitLarge > 0 : hasLargeFile(node) && !canHoldLargeFiles(folder);

    const std::string path = folder + "/" + escapeName(node->name());
    const std::string part = path + ".part";
    logLine("copy to " + path + ": " + std::to_string(size.files) + " files, " + std::to_string(size.bytes) + " bytes"
        + (split ? ", split at 4 GB" : ""));
    removeAll(part);
    Copier copier(options, job, split);
    try {
        if (node->isFolder()) {
            copier.copy(node, part, "");
            if (!copier.result.files && job.problems().size() > problemsBefore)
                throw Error("Nothing could be read. " + job.problems().back()); // An earlier dump stays.
            job.say("Finishing");
            if (options.checksums && !copier.checksums.empty())
                writeText(part + "/SHA256SUMS", copier.checksums);
            if (!copier.renamed.empty())
                writeText(part + "/RENAMED.txt", "These names have characters that the console cannot show on an SD card.\n"
                    "To get them back, run on the PC: python3 yadt.py names <this folder>\n\n" + copier.renamed);
            const auto problems = job.problems();
            if (problems.size() > problemsBefore) {
                std::string text = "These parts could not be read and are missing from this dump:\n\n";
                for (std::size_t i = problemsBefore; i < problems.size(); i++)
                    text += problems[i] + "\n";
                writeText(part + "/PROBLEMS.txt", text);
            }
            putInPlace(path);
        } else {
            copier.copy(node, part, "");
            if (!copier.result.files)
                throw Error(job.problems().back());
            // A split file is "name.part.00", ...: each piece gets its place.
            if (copier.result.split) {
                removeAll(path);
                for (u64 i = 0; i * PieceSize < node->size(); i++) {
                    char number[24];
                    std::snprintf(number, sizeof(number), ".%02llu", static_cast<unsigned long long>(i));
                    removeAll(path + number);
                    if (rename((part + number).c_str(), (path + number).c_str()))
                        fail("Cannot rename", part + number);
                }
            } else
                putInPlace(path);
            if (options.checksums)
                writeText(path + ".sha256", copier.checksums.substr(0, 64) + "  " + escapeName(node->name()) + "\n");
            removeAll(path + ".PROBLEMS.txt");
            const auto problems = job.problems();
            if (problems.size() > problemsBefore) {
                std::string text = "These parts could not be read. This file has zeros in their place:\n\n";
                for (std::size_t i = problemsBefore; i < problems.size(); i++)
                    text += problems[i] + "\n";
                writeText(path + ".PROBLEMS.txt", text);
            }
        }
    } catch (...) {
        // Also the pieces of a split file.
        for (u64 i = 0; !node->isFolder() && split && i * PieceSize < node->size(); i++) {
            char number[24];
            std::snprintf(number, sizeof(number), ".%02llu", static_cast<unsigned long long>(i));
            removeAll(part + number);
        }
        removeAll(part);
        throw;
    }
    copier.result.path = path;
    logLine("copied " + std::to_string(copier.result.files) + " files, " + std::to_string(copier.result.bytes) + " bytes");
    return copier.result;
}

} // namespace yadt
