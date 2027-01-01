// SPDX-License-Identifier: GPL-3.0-or-later
#include "bookmarks.hpp"

#include "output.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace yadt {

static const char* const Start = "# YADT's bookmarks. One in each line: the link, a space, and a name if you like.";

/// No line breaks, and no spaces at the ends or several together.
static std::string oneLine(const std::string& text)
{
    std::string out;
    for (const char c : text) {
        if (static_cast<u8>(c) > ' ')
            out += c;
        else if (!out.empty() && out.back() != ' ')
            out += ' ';
    }
    if (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

std::string Bookmark::title() const
{
    if (!name.empty())
        return name;
    const std::size_t at = link.find("://");
    return at == std::string::npos ? link : link.substr(at + 3);
}

std::vector<Bookmarks::Line> Bookmarks::read(const std::string& text)
{
    std::vector<Line> lines;
    std::size_t at = text.compare(0, 3, "\xef\xbb\xbf") ? 0 : 3; // Some editors of Windows put this in front.
    while (at < text.size()) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        Line line;
        line.text = text.substr(at, end - at);
        if (!line.text.empty() && line.text.back() == '\r')
            line.text.pop_back();
        const std::string tidy = oneLine(line.text);
        if (!tidy.empty() && tidy[0] != '#') {
            const std::size_t space = std::min(tidy.find(' '), tidy.size());
            line.isBookmark = true;
            line.bookmark = { tidy.substr(0, space), oneLine(tidy.substr(space)) };
        }
        lines.push_back(std::move(line));
        at = end + 1;
    }
    return lines;
}

std::string Bookmarks::write(const std::vector<Line>& lines)
{
    std::string text;
    for (const auto& line : lines)
        text += (line.isBookmark ? line.bookmark.link + (line.bookmark.name.empty() ? "" : " " + line.bookmark.name) : line.text) + "\n";
    return text;
}

void Bookmarks::load()
{
    struct stat info;
    // Without electricity at the wrong moment, the new file still has the name that it was written under.
    std::ifstream file(stat(path_.c_str(), &info) ? path_ + ".part" : path_, std::ios::binary);
    std::stringstream text;
    if (file)
        text << file.rdbuf();
    auto lines = read(text.str());
    const std::lock_guard<std::mutex> lock(mutex_);
    lines_ = std::move(lines);
    version_++;
}

std::vector<Bookmark> Bookmarks::list() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Bookmark> list;
    for (const auto& line : lines_)
        if (line.isBookmark)
            list.push_back(line.bookmark);
    return list;
}

std::string Bookmarks::text() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return write(lines_);
}

unsigned Bookmarks::version() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return version_;
}

/// With the mutex locked. What is in memory changes only when it is on the card.
void Bookmarks::save(std::vector<Line> lines)
{
    const std::string text = write(lines), part = path_ + ".part";
    try {
        OutputFile file(part, 0);
        file.write(0, text.data(), text.size());
        file.finish(text.size());
    } catch (...) {
        removeAll(part);
        throw;
    }
    putInPlace(path_);
    lines_ = std::move(lines);
    version_++;
}

std::vector<Bookmarks::Line>::iterator Bookmarks::find(std::vector<Line>& lines, std::size_t index) const
{
    const auto line = std::find_if(lines.begin(), lines.end(), [&index](const Line& one) { return one.isBookmark && !index--; });
    if (line == lines.end())
        throw Error("This bookmark is not there any more");
    return line;
}

/// As a line of its own that reads the same again.
static Bookmark checked(const Bookmark& bookmark)
{
    std::string link = oneLine(bookmark.link);
    for (std::size_t at; (at = link.find(' ')) != std::string::npos;)
        link.replace(at, 1, "%20");
    if (link.empty() || link[0] == '#')
        throw Error("There is no link");
    return { link, oneLine(bookmark.name) };
}

void Bookmarks::add(const Bookmark& bookmark)
{
    Line line;
    line.isBookmark = true;
    line.bookmark = checked(bookmark);
    const std::lock_guard<std::mutex> lock(mutex_);
    auto lines = lines_;
    if (lines.empty())
        lines.push_back({ Start, false, {} });
    lines.push_back(std::move(line));
    save(std::move(lines));
}

void Bookmarks::change(std::size_t index, const Bookmark& bookmark)
{
    const Bookmark now = checked(bookmark);
    const std::lock_guard<std::mutex> lock(mutex_);
    auto lines = lines_;
    find(lines, index)->bookmark = now;
    save(std::move(lines));
}

void Bookmarks::remove(std::size_t index)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    auto lines = lines_;
    lines.erase(find(lines, index));
    save(std::move(lines));
}

void Bookmarks::setText(const std::string& text)
{
    auto lines = read(text);
    const std::lock_guard<std::mutex> lock(mutex_);
    save(std::move(lines));
}

} // namespace yadt
