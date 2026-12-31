// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "job.hpp"
#include "node.hpp"
#include "sha256.hpp"

namespace yadt {

/// Larger files do not fit on a FAT32 card and get split into pieces "name.00", "name.01", ...
constexpr u64 PieceSize = 0xffff0000;

/// Whether a file over 4 GiB can be in this folder.
bool canHoldLargeFiles(const std::string& folder);
/// Creates a folder and those above it. Throws an Error.
void makeFolders(const std::string& path);
/// Deletes a file, or a folder with everything in it. Not finding it is fine.
void removeAll(const std::string& path);

/// A file on the SD card, written at any place, split where the card needs that.
class OutputFile {
public:
    /// `pieceSize` 0: never split.
    OutputFile(std::string path, u64 pieceSize);
    ~OutputFile();
    void write(u64 offset, const void* data, std::size_t size);
    /// Closes the file, cuts it to `size` and checks that this is what the card has.
    void finish(u64 size);
    /// The files it is made of.
    std::vector<std::string> pieces() const;
    void close();

private:
    std::string piecePath(u64 index) const;
    void openPiece(u64 index);
    void closePiece();
    std::string path_;
    u64 pieceSize_;
    int file_ = -1;
    u64 piece_ = 0, count_ = 0;
};

/// Reads a whole file in large pieces, with the next ones read while `sink` works.
void stream(Reader& reader, u64 size, const Job& job, const std::function<void(const u8*, std::size_t)>& sink);

struct CopyOptions {
    bool verify = false;     ///< Read everything back and compare.
    bool checksums = true;   ///< Add the SHA-256 of each file.
    bool tar = false;        ///< Pack a folder into one TAR, which the card takes much faster than many small files.
    int splitLarge = -1;     ///< 1 or 0; -1: find out whether the card needs it.
    /// Bytes free in the folder; empty: do not check.
    std::function<u64(const std::string&)> freeSpace;
};

struct CopyResult {
    std::string path;
    u64 files = 0, bytes = 0;
    bool split = false;
    u64 renamed = 0; ///< Files whose names had to be escaped.
};

/// Copies a file or folder to `folder` on the SD card.
///
/// It is written under a name ending in ".part" and gets its real name only when complete, in
/// place of an earlier dump. Files that cannot be read are listed in the job's problems and in
/// PROBLEMS.txt; everything else is still copied. In a TAR, such a file has zeros in its place. When cancelled, nothing stays behind.
CopyResult copyTo(const NodePtr& node, const std::string& folder, const CopyOptions& options, Job& job);

/// Puts a finished file or folder "<path>.part" in place of `path`, and checks that it is there.
void putInPlace(const std::string& path);
/// The same for a finished file that may be in pieces, "<path>.part.00" and so on. Returns whether
/// it stays in pieces: one alone gets the plain name.
bool putInPlace(const OutputFile& out, const std::string& path);
/// Deletes a file that did not get finished.
void discard(OutputFile& out);

} // namespace yadt
