// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "common.hpp"

#include <mutex>

namespace yadt {

struct Bookmark {
    std::string link, name;
    /// Its name, or the link without "https://".
    std::string title() const;
};

/// Links that are kept in a text file on the SD card, one in each line: the link, a space, and a name if there is one.
/// So a PC can edit them as well. Lines with a "#" in front and empty ones stay where they are.
///
/// Every change is on the card when the function returns, or it throws an Error. May be used from several threads.
class Bookmarks {
public:
    explicit Bookmarks(std::string path) : path_(std::move(path)) {}
    /// Reads the file anew. None is fine.
    void load();
    std::vector<Bookmark> list() const;
    void add(const Bookmark& bookmark);
    void change(std::size_t index, const Bookmark& bookmark);
    void remove(std::size_t index);
    /// The whole file.
    std::string text() const;
    void setText(const std::string& text);
    /// Another number after each change.
    unsigned version() const;

private:
    struct Line {
        std::string text; ///< Of one that is no bookmark.
        bool isBookmark = false;
        Bookmark bookmark;
    };
    static std::vector<Line> read(const std::string& text);
    static std::string write(const std::vector<Line>& lines);
    std::vector<Line>::iterator find(std::vector<Line>& lines, std::size_t index) const;
    void save(std::vector<Line> lines);

    const std::string path_;
    mutable std::mutex mutex_;
    std::vector<Line> lines_;
    unsigned version_ = 0;
};

} // namespace yadt
