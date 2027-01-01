// SPDX-License-Identifier: GPL-3.0-or-later
#include "net.hpp"

#include "log.hpp"
#include "output.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace yadt {

/// How long a wait lasts before looking whether to stop.
static constexpr int SliceMs = 200;

Socket& Socket::operator=(Socket&& other) noexcept
{
    if (this != &other) {
        close();
        file_ = other.file_;
        stop_ = other.stop_;
        patience_ = other.patience_;
        other.file_ = -1;
    }
    return *this;
}

void Socket::close()
{
    if (file_ >= 0)
        ::close(file_);
    file_ = -1;
}

static void setBlocking(int file, bool blocking)
{
    const int flags = fcntl(file, F_GETFL, 0);
    fcntl(file, F_SETFL, blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK);
}

Socket Socket::adopt(int file, const std::atomic<bool>* stop, int patience)
{
    Socket socket(file);
    if (socket) {
        setBlocking(file, false);
        socket.setStop(stop, patience);
        socket.tune();
    }
    return socket;
}

Socket Socket::connect(u32 address, u16 port, const std::atomic<bool>* stop, int seconds, int buffer)
{
    Socket socket(::socket(AF_INET, SOCK_STREAM, 0));
    if (!socket)
        throw Error("Cannot open a network connection");
    socket.setStop(stop, seconds);
    socket.tune(buffer);
    setBlocking(socket.file_, false);
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = address;
    if (::connect(socket.file_, reinterpret_cast<sockaddr*>(&to), sizeof(to))) {
        if (errno != EINPROGRESS)
            throw Error("Cannot connect to " + addressText(address) + ": " + std::strerror(errno));
        socket.wait(POLLOUT);
        int error = 0;
        socklen_t size = sizeof(error);
        getsockopt(socket.file_, SOL_SOCKET, SO_ERROR, &error, &size);
        if (error)
            throw Error("Cannot connect to " + addressText(address) + ": " + std::strerror(error));
    }
    return socket;
}

void Socket::tune(int buffer)
{
    int one = 1, size = UsualBuffer;
    setsockopt(file_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(file_, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
    while (setsockopt(file_, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof(buffer)) && buffer > UsualBuffer / 4)
        buffer -= buffer / 4;
}

bool Socket::readable(int milliseconds)
{
    pollfd wait = { file_, POLLIN, 0 };
    return poll(&wait, 1, milliseconds) > 0;
}

void Socket::wait(short events)
{
    for (int waited = 0; waited < patience_ * 1000; waited += SliceMs) {
        if (stop_ && *stop_)
            throw Cancelled();
        pollfd wait = { file_, events, 0 };
        const int count = poll(&wait, 1, SliceMs);
        if (count > 0)
            return;
        if (count < 0 && errno != EINTR)
            throw Error(std::string("Network error: ") + std::strerror(errno));
    }
    throw Error("The other side did not answer in time");
}

void Socket::send(const void* data, std::size_t size)
{
    const u8* p = static_cast<const u8*>(data);
    while (size) {
        wait(POLLOUT);
        const ssize_t count = ::send(file_, p, std::min<std::size_t>(size, 0x40000), MSG_NOSIGNAL);
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            continue;
        if (count <= 0)
            throw Error("The connection was closed");
        p += count;
        size -= count;
    }
}

std::size_t Socket::receiveSome(void* data, std::size_t size)
{
    while (true) {
        wait(POLLIN);
        const ssize_t count = ::recv(file_, data, size, 0);
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            continue;
        if (count < 0)
            throw Error("The connection broke off");
        return count;
    }
}

void Socket::receive(void* data, std::size_t size)
{
    u8* p = static_cast<u8*>(data);
    while (size) {
        const std::size_t count = receiveSome(p, size);
        if (!count)
            throw Error("The connection was closed");
        p += count;
        size -= count;
    }
}

u32 Socket::peer() const
{
    sockaddr_in address = {};
    socklen_t size = sizeof(address);
    getpeername(file_, reinterpret_cast<sockaddr*>(&address), &size);
    return address.sin_addr.s_addr;
}

u32 Socket::own() const
{
    sockaddr_in address = {};
    socklen_t size = sizeof(address);
    getsockname(file_, reinterpret_cast<sockaddr*>(&address), &size);
    return address.sin_addr.s_addr;
}

std::string addressText(u32 address)
{
    u8 part[4];
    std::memcpy(part, &address, 4);
    return std::to_string(part[0]) + "." + std::to_string(part[1]) + "." + std::to_string(part[2]) + "." + std::to_string(part[3]);
}

// Server

void Server::start(u16 port, int limit, Handler handler)
{
    stop();
    Socket listener(::socket(AF_INET, SOCK_STREAM, 0));
    if (!listener)
        throw Error("Cannot open a network connection");
    int one = 1;
    setsockopt(listener.file(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listener.file(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) || listen(listener.file(), limit))
        throw Error("Port " + std::to_string(port) + " is in use by something else on the console");
    socklen_t size = sizeof(address);
    getsockname(listener.file(), reinterpret_cast<sockaddr*>(&address), &size);
    port_ = ntohs(address.sin_port);
    setBlocking(listener.file(), false);
    listener_ = std::move(listener);
    handler_ = std::move(handler);
    stopping_ = false;
    thread_ = std::thread([this, limit] { run(limit); });
}

void Server::run(int limit)
{
    while (!stopping_) {
        for (auto client = clients_.begin(); client != clients_.end();) {
            if ((*client)->finished) {
                (*client)->thread.join();
                client = clients_.erase(client);
            } else
                ++client;
        }
        // At the limit new connections wait in the queue instead of being refused.
        if (static_cast<int>(clients_.size()) >= limit) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (!listener_.readable(SliceMs))
            continue;
        const int file = accept(listener_.file(), nullptr, nullptr);
        if (file < 0) {
            // The console can close all sockets when it sleeps; do not spin then.
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        clients_.push_back(std::make_unique<Client>());
        Client* client = clients_.back().get();
        active_++;
        client->thread = std::thread([this, client, file] {
            Socket socket = Socket::adopt(file, &stopping_, 300);
            try {
                handler_(socket);
            } catch (const Cancelled&) {
            } catch (const std::exception& error) {
                logLine("port " + std::to_string(port_) + ": " + error.what());
            }
            socket.close();
            active_--;
            client->finished = true;
        });
    }
}

void Server::stop()
{
    stopping_ = true;
    if (thread_.joinable())
        thread_.join();
    for (const auto& client : clients_)
        client->thread.join();
    clients_.clear();
    listener_.close();
}

void Traffic::busyWith(const std::string& name)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    current_ = name;
}

std::string Traffic::current() const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    return current_;
}

namespace {
/// The rest of a file, as a Reader that starts at 0.
class Tail : public Reader {
public:
    Tail(Reader& whole, u64 offset) : whole_(whole), offset_(offset) {}
    void read(u64 offset, void* data, std::size_t size) override { whole_.read(offset_ + offset, data, size); }
private:
    Reader& whole_;
    u64 offset_;
};
} // namespace

void sendFile(Socket& socket, const NodePtr& file, u64 offset, u64 size, Traffic& traffic)
{
    traffic.busyWith(file->name());
    const auto reader = file->open();
    Tail tail(*reader, offset);
    const Job job;
    try {
        stream(tail, size, job, [&](const u8* data, std::size_t count) {
            socket.send(data, count);
            traffic.bytes += count;
        });
    } catch (const Cancelled&) {
        throw;
    } catch (const Error& error) {
        throw Error(file->name() + ": " + error.what());
    }
    traffic.files++;
}

} // namespace yadt
