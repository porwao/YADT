// SPDX-License-Identifier: GPL-3.0-or-later
#include "download.hpp"

#include "link.hpp"
#include "log.hpp"
#include "lookup.hpp"
#include "output.hpp"
#include "secure.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <thread>

namespace yadt {

namespace {

constexpr u64 Unknown = ~0ULL;
constexpr std::size_t ChunkSize = 0x200000;
constexpr int MostHops = 10, MostFailures = 8, MostRestarts = 3;

/// The connection broke off, or the server is busy. It may work a little later.
struct Broken : Error {
    using Error::Error;
};

/// Anything that goes wrong in the network is worth another try, except that somebody else answers.
template <typename Work>
auto online(const Work& work)
{
    try {
        return work();
    } catch (const Cancelled&) {
        throw;
    } catch (const NotTrusted&) {
        throw;
    } catch (const Error& error) {
        throw Broken(error.what());
    }
}

/// Digits only, and nothing else; Unknown if it is not that.
u64 numberIn(const std::string& text)
{
    if (text.empty() || text.size() > 18 || text.find_first_not_of("0123456789") != std::string::npos)
        return Unknown;
    return std::stoull(text);
}

/// An answer of a server: its head, and then the file, piece by piece.
class Response {
public:
    Response(Socket socket, std::unique_ptr<SecureSocket> secure) : plain_(std::move(socket)), secure_(std::move(secure)) {}

    void send(const std::string& text)
    {
        online([&] { secure_ ? secure_->send(text.data(), text.size()) : plain_.send(text); });
    }

    void readHead()
    {
        do {
            const std::string first = line();
            const std::size_t space = first.find(' ');
            const u64 code = space == std::string::npos ? Unknown : numberIn(first.substr(space + 1, 3));
            if (first.compare(0, 5, "HTTP/") || code < 100 || code > 999)
                throw Error("What answered is not a web server");
            status = static_cast<int>(code);
            headers_.clear();
            std::size_t size = 0;
            for (std::string text; !(text = line()).empty();) {
                size += text.size();
                if (size > 0x20000)
                    throw Error("The server's answer makes no sense");
                const std::size_t colon = text.find(':');
                if (colon == std::string::npos)
                    continue;
                const std::size_t start = text.find_first_not_of(" \t", colon + 1);
                std::string value = start == std::string::npos ? "" : text.substr(start);
                value.resize(value.find_last_not_of(" \t") + 1);
                headers_.emplace_back(lowerCase(text.substr(0, colon)), value);
            }
        } while (status < 200);

        const std::string coding = lowerCase(header("transfer-encoding"));
        chunked_ = coding == "chunked";
        if (!chunked_ && !coding.empty() && coding != "identity")
            throw Error("The server sends the file in a form that YADT does not know: " + coding);
        if (!chunked_)
            left_ = length = header("content-length").empty() ? Unknown : numberIn(header("content-length"));
        if (length == Unknown && !chunked_ && !header("content-length").empty())
            throw Error("The server's answer makes no sense");
    }

    /// Reads up to `size` bytes of the file; 0 at its end. Throws Broken if it ends too early.
    std::size_t read(void* data, std::size_t size)
    {
        if (ended_)
            return 0;
        if (chunked_ && !left_) {
            if (!first_ && !line().empty())
                throw Broken("The server's answer makes no sense");
            first_ = false;
            const std::string text = line();
            const std::size_t end = std::min(text.find_first_not_of("0123456789abcdefABCDEF"), text.size());
            if (!end || end > 15)
                throw Broken("The server's answer makes no sense");
            left_ = std::stoull(text.substr(0, end), nullptr, 16);
            if (!left_) {
                while (!line().empty())
                    ;
                ended_ = true;
                return 0;
            }
        }
        if (!left_)
            return 0;
        const std::size_t count = receive(data, static_cast<std::size_t>(std::min<u64>(size, left_)));
        if (!count && left_ != Unknown)
            throw Broken("The connection broke off");
        if (left_ != Unknown)
            left_ -= count;
        return count;
    }

    /// The first one with this name, in lower case; empty: there is none.
    std::string header(const std::string& name) const
    {
        for (const auto& header : headers_)
            if (header.first == name)
                return header.second;
        return "";
    }
    const std::vector<std::pair<std::string, std::string>>& headers() const { return headers_; }

    int status = 0;
    u64 length = Unknown;

private:
    /// A few bytes come from what is there already, many go where they belong at once.
    std::size_t receive(void* data, std::size_t size)
    {
        const auto fetch = [this](void* to, std::size_t count) {
            return online([&] { return secure_ ? secure_->receiveSome(to, count) : plain_.receiveSome(to, count); });
        };
        if (at_ == end_ && size >= ahead_.size())
            return fetch(data, size);
        if (at_ == end_) {
            at_ = 0;
            end_ = fetch(ahead_.data(), ahead_.size());
        }
        const std::size_t count = std::min(size, end_ - at_);
        std::memcpy(data, &ahead_[at_], count);
        at_ += count;
        return count;
    }

    std::string line()
    {
        std::string text;
        for (char c; text.size() < 0x8000;) {
            if (!receive(&c, 1))
                throw Broken("The connection broke off");
            if (c == '\n') {
                if (!text.empty() && text.back() == '\r')
                    text.pop_back();
                return text;
            }
            text += c;
        }
        throw Error("The server's answer makes no sense");
    }

    Socket plain_;
    std::unique_ptr<SecureSocket> secure_;
    Bytes ahead_ = Bytes(0x4000);
    std::size_t at_ = 0, end_ = 0;
    std::vector<std::pair<std::string, std::string>> headers_;
    bool chunked_ = false, first_ = true, ended_ = false;
    u64 left_ = 0; ///< In this chunk, or in all.
};

class Asker {
public:
    Asker(const DownloadOptions& options, Job& job) : options_(options), job_(job) {}

    /// Follows a link to a file, from byte `at` on if it is still the one with this `mark`.
    Response open(const Link& start, u64 at, const std::string& mark)
    {
        link = start;
        for (int hops = 0; hops <= MostHops; hops++) {
            job_.check();
            encrypted = encrypted && link.secure;
            Response response = ask(at, mark);
            const int status = response.status;
            const std::string to = response.header("location");
            if ((status != 301 && status != 302 && status != 303 && status != 307 && status != 308) || to.empty())
                return response;
            link = follow(link, to);
        }
        throw Error("The server only sends YADT from one address to the next");
    }

    Link link; ///< Where the last answer came from.
    bool encrypted = true;

private:
    Response connect()
    {
        u32 address = addressIn(link.host);
        std::vector<u32> addresses = { address };
        if (!address) {
            auto& known = addresses_[link.host];
            try {
                if (known.empty())
                    known = options_.lookUp(link.host, &job_.cancel);
            } catch (const NoAnswer& error) {
                throw Broken(error.what());
            }
            addresses = known;
        }
        if (link.secure && !trust_)
            trust_ = std::make_unique<Trust>(options_.certificates);
        return online([&] {
            for (std::size_t i = 0;; i++) {
                try {
                    Socket socket = Socket::connect(addresses.at(i), link.port, &job_.cancel, 10, 0x100000);
                    socket.setStop(&job_.cancel, options_.patience);
                    if (!link.secure)
                        return Response(std::move(socket), nullptr);
                    return Response(Socket(), std::make_unique<SecureSocket>(std::move(socket), link.host, *trust_));
                } catch (const Cancelled&) {
                    throw;
                } catch (const NotTrusted&) {
                    throw;
                } catch (const Error& error) {
                    logLine(link.host + ": " + error.what());
                    if (i + 1 >= std::min<std::size_t>(addresses.size(), 3)) {
                        addresses_.erase(link.host); // Perhaps it has moved.
                        throw Error("No connection to " + link.host + ": " + error.what());
                    }
                }
            }
        });
    }

    Response ask(u64 at, const std::string& mark)
    {
        job_.say("Asking " + link.host);
        Response response = connect();
        auto& cookies = cookies_[(link.secure ? "s " : "") + link.host];
        std::string cookie;
        for (const auto& one : cookies)
            cookie += (cookie.empty() ? "" : "; ") + one.first + "=" + one.second;
        // Says nothing about the console or whoever uses it.
        response.send("GET " + link.target + " HTTP/1.1\r\nHost: " + link.host + (link.port == (link.secure ? 443 : 80) ? "" : ":" + std::to_string(link.port))
            + "\r\nUser-Agent: Downloader/1.0\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n"
            + (cookie.empty() ? "" : "Cookie: " + cookie + "\r\n")
            + (at ? "Range: bytes=" + std::to_string(at) + "-\r\nIf-Range: " + mark + "\r\n" : "") + "\r\n");
        response.readHead();
        // Some servers only go on when they get back what they gave. Nobody else does, and nothing is kept.
        for (const auto& header : response.headers()) {
            const std::string one = header.second.substr(0, header.second.find(';'));
            const std::size_t equal = one.find('=');
            if (header.first == "set-cookie" && equal != std::string::npos && equal && cookies.size() < 50)
                cookies[one.substr(0, equal)] = one.substr(equal + 1);
        }
        return response;
    }

    const DownloadOptions& options_;
    Job& job_;
    std::unique_ptr<Trust> trust_;
    std::map<std::string, std::vector<u32>> addresses_;
    std::map<std::string, std::map<std::string, std::string>> cookies_;
};

struct FreeDeleter {
    void operator()(u8* p) const { std::free(p); }
};
using Buffer = std::unique_ptr<u8, FreeDeleter>;

/// Writes in a thread of its own, so that the network does not wait for the SD card.
class Writer {
public:
    explicit Writer(OutputFile& out) : out_(out)
    {
        for (int i = 0; i < 4; i++) {
            free_.emplace_back(static_cast<u8*>(aligned_alloc(0x1000, ChunkSize)));
            if (!free_.back())
                throw Error("Out of memory");
        }
        thread_ = std::thread([this] { work(); });
    }
    ~Writer()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        changed_.notify_all();
        thread_.join();
    }

    /// Takes over what is next in the file.
    void write(const u8* data, std::size_t size)
    {
        while (size) {
            if (!buffer_) {
                std::unique_lock<std::mutex> lock(mutex_);
                changed_.wait(lock, [this] { return !free_.empty() || error_; });
                if (error_)
                    std::rethrow_exception(error_);
                buffer_ = std::move(free_.front());
                free_.pop_front();
            }
            const std::size_t part = std::min(size, ChunkSize - filled_);
            std::memcpy(buffer_.get() + filled_, data, part);
            filled_ += part;
            data += part;
            size -= part;
            if (filled_ == ChunkSize)
                pass();
        }
    }
    /// Waits until everything is written.
    void flush()
    {
        pass();
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [this] { return (full_.empty() && !writing_) || error_; });
        if (error_)
            std::rethrow_exception(error_);
    }
    /// What comes next goes to the start of the file.
    void restart()
    {
        flush();
        at_ = 0;
        sha_ = Sha256();
    }
    Hash finish()
    {
        flush();
        return sha_.finish();
    }

private:
    void pass()
    {
        if (!buffer_)
            return;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            full_.emplace_back(std::move(buffer_), filled_);
        }
        filled_ = 0;
        changed_.notify_all();
    }

    void work()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (true) {
            changed_.wait(lock, [this] { return !full_.empty() || stop_; });
            if (stop_ || error_)
                return;
            auto chunk = std::move(full_.front());
            full_.pop_front();
            writing_ = true;
            lock.unlock();
            std::exception_ptr error;
            try {
                sha_.update(chunk.first.get(), chunk.second);
                out_.write(at_, chunk.first.get(), chunk.second);
                at_ += chunk.second;
            } catch (...) {
                error = std::current_exception();
            }
            lock.lock();
            writing_ = false;
            error_ = error;
            free_.push_back(std::move(chunk.first));
            changed_.notify_all();
        }
    }

    OutputFile& out_;
    Buffer buffer_; ///< Being filled.
    std::size_t filled_ = 0;
    // Only the thread uses these while there is something to write.
    u64 at_ = 0;
    Sha256 sha_;

    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Buffer> free_;
    std::deque<std::pair<Buffer, std::size_t>> full_;
    std::exception_ptr error_;
    bool writing_ = false, stop_ = false;
    std::thread thread_;
};

/// What tells whether a file is still the same later. Empty: nothing does.
std::string markOf(const Response& response)
{
    const std::string tag = response.header("etag");
    return !tag.empty() && tag[0] == '"' ? tag : response.header("last-modified");
}

/// Throws an Error if the answer is not a file.
void checkStatus(const Response& response, const std::string& host)
{
    const int status = response.status;
    const std::string code = " (" + std::to_string(status) + ")";
    if (status == 200 || status == 206)
        return;
    if (status == 404 || status == 410)
        throw Error("The server " + host + " has no such file" + code + ". Is the link right?");
    if (status == 401 || status == 403 || status == 407)
        throw Error("The server " + host + " does not give this file to YADT" + code + ". It may need a login or a browser.");
    if (status == 408 || status == 429 || status >= 500)
        throw Broken("The server " + host + " is too busy or has a problem" + code);
    throw Error("The server " + host + " did not send a file" + code);
}

bool isPage(const Response& response, const Link& link)
{
    std::string type = lowerCase(response.header("content-type"));
    type.resize(std::min(type.find_first_of("; "), type.size()));
    if (type != "text/html" && type != "application/xhtml+xml")
        return false;
    if (!lowerCase(response.header("content-disposition")).compare(0, 10, "attachment"))
        return false;
    const std::string name = lowerCase(nameInLink(link));
    const auto endsIn = [&name](const std::string& end) { return name.size() > end.size() && !name.compare(name.size() - end.size(), end.size(), end); };
    return !endsIn(".html") && !endsIn(".htm") && !endsIn(".xhtml");
}

/// Whether an answer goes on at byte `at` of a file of this size.
bool goesOn(const Response& response, u64 at, u64 size)
{
    if (response.status != 206)
        return false;
    const std::string range = response.header("content-range"), start = "bytes " + std::to_string(at) + "-";
    if (range.compare(0, start.size(), start))
        return false;
    const u64 whole = numberIn(range.substr(std::min(range.find('/'), range.size() - 1) + 1));
    return size == Unknown || whole == Unknown || whole == size;
}

/// The link for the log, which people show to others: what is behind the "?" can be a key.
std::string shortText(Link link)
{
    const std::size_t query = link.target.find('?');
    if (query != std::string::npos)
        link.target.replace(query, std::string::npos, "?...");
    return link.text();
}

} // namespace

Downloaded download(const std::string& text, const DownloadOptions& options, Job& job)
{
    const Link start = readLink(text);
    logLine("download " + shortText(start));
    makeFolders(options.folder);
    Asker asker(options, job);
    std::unique_ptr<OutputFile> out;
    std::unique_ptr<Writer> writer;
    Downloaded result;
    std::string name, mark;
    u64 at = 0, size = Unknown;
    int failures = 0, restarts = 0;
    const auto need = [&] { // Finds out at the start, and not hours later.
        job.total = size == Unknown ? 0 : size;
        const u64 free = options.freeSpace && size != Unknown ? options.freeSpace(options.folder) : Unknown;
        if (free != Unknown && size + 0x1000000 > free)
            throw Error("Not enough space on the SD card: this file has " + sizeText(size) + ", but only " + sizeText(free) + " are free");
    };
    try {
        Bytes buffer(0x40000);
        while (true) {
            try {
                Response response = asker.open(start, mark.empty() ? 0 : at, mark);
                if (out && response.status == 416) { // It is shorter now than what is here.
                    mark.clear();
                    throw Broken("The file on the server has changed");
                }
                checkStatus(response, asker.link.host);
                if (!out) {
                    if (isPage(response, asker.link))
                        throw Error("This link leads to a web page and not to a file. YADT has no browser: it needs the link of the file itself. "
                                    "In a browser on a phone or PC, hold or right-click the download button to copy it.");
                    size = response.length;
                    need();
                    name = nameInHeader(response.header("content-disposition"));
                    for (const Link& link : { asker.link, start })
                        if (name.empty())
                            name = nameInLink(link);
                    name = freeName(options.folder, nameForCard(name.empty() ? start.host : name));
                    result.path = options.folder + "/" + name;
                    result.server = asker.link.host;
                    const bool pieces = size > 0xffffffff && !canHoldLargeFiles(options.folder);
                    logLine("from " + shortText(asker.link) + " to " + result.path + ", " + (size == Unknown ? "unknown size" : std::to_string(size) + " bytes")
                        + (pieces ? ", in pieces if over 4 GB" : ""));
                    out = std::make_unique<OutputFile>(result.path + ".part", pieces ? PieceSize : 0);
                    writer = std::make_unique<Writer>(*out);
                } else if (!goesOn(response, at, size)) {
                    if (response.status != 200)
                        throw Error("The server cannot go on where the connection broke off");
                    if (at && ++restarts > MostRestarts)
                        throw Error("The connection breaks off again and again, and the server can only send the file from its start");
                    writer->restart();
                    at = 0;
                    size = response.length;
                    need();
                }
                mark = markOf(response);
                job.say(name);
                job.done = at;
                while (const std::size_t count = response.read(buffer.data(), buffer.size())) {
                    writer->write(buffer.data(), count);
                    at += count;
                    failures = 0;
                    job.done = at;
                    job.check();
                }
                break;
            } catch (const Broken& error) {
                if (++failures > (out ? MostFailures : 2))
                    throw Error(error.what() + (at ? ". " + sizeText(at) + (size == Unknown ? "" : " of " + sizeText(size)) + " had arrived." : std::string()));
                logLine(std::string("download: ") + error.what() + ", at " + std::to_string(at));
                job.say((name.empty() ? "" : name + "\n") + error.what() + ". Trying again.");
                for (int left = std::min(options.pause << (failures - 1), 15 * options.pause); left > 0; left -= 100) {
                    job.check();
                    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(left, 100)));
                }
            }
        }
        job.say(name + "\nFinishing");
        if (!at)
            throw Error("The file at this link is empty");
        result.hash = writer->finish();
        writer.reset();
        out->finish(at);
        result.split = putInPlace(*out, result.path);
    } catch (...) {
        writer.reset();
        if (out)
            discard(*out);
        throw;
    }
    result.size = at;
    result.encrypted = asker.encrypted;
    logLine("downloaded " + std::to_string(at) + " bytes, SHA-256 " + hex(result.hash.data(), result.hash.size()));
    return result;
}

} // namespace yadt
