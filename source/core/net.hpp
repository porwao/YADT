// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "job.hpp"
#include "node.hpp"

#include <functional>
#include <list>
#include <memory>
#include <thread>

namespace yadt {

/// A TCP connection. Every wait ends when `stop` is set or after `patience` seconds without a byte.
class Socket {
public:
    Socket() = default;
    explicit Socket(int file) : file_(file) {}
    /// Takes over a new connection.
    static Socket adopt(int file, const std::atomic<bool>* stop, int patience);
    Socket(Socket&& other) noexcept : file_(other.file_), stop_(other.stop_), patience_(other.patience_) { other.file_ = -1; }
    Socket& operator=(Socket&& other) noexcept;
    ~Socket() { close(); }

    /// `address` in network order, as the console's functions give it. Throws an Error.
    static Socket connect(u32 address, u16 port, const std::atomic<bool>* stop, int seconds, int buffer = UsualBuffer);

    explicit operator bool() const { return file_ >= 0; }
    void close();
    void setStop(const std::atomic<bool>* stop, int patience) { stop_ = stop; patience_ = patience; }
    static constexpr int UsualBuffer = 0x40000;
    /// For transfers: no delay, and large buffers. The one for receiving gets as large as the system allows, up to
    /// `buffer`: a server far away sends only that much at a time before it waits for an answer.
    void tune(int buffer = UsualBuffer);
    void send(const void* data, std::size_t size);
    void send(const std::string& text) { send(text.data(), text.size()); }
    /// Receives exactly `size` bytes.
    void receive(void* data, std::size_t size);
    /// Receives up to `size` bytes; 0 at the end of the connection.
    std::size_t receiveSome(void* data, std::size_t size);
    /// Whether something can be received now, or within `milliseconds`.
    bool readable(int milliseconds);
    /// The other side's and the own address, in network order.
    u32 peer() const;
    u32 own() const;
    int file() const { return file_; }
    const std::atomic<bool>* stopFlag() const { return stop_; }

private:
    void wait(short events);
    int file_ = -1;
    const std::atomic<bool>* stop_ = nullptr;
    int patience_ = 60;
};

/// "192.168.1.20" for an address in network order.
std::string addressText(u32 address);

/// Waits for connections and runs a function for each in a thread of its own.
class Server {
public:
    using Handler = std::function<void(Socket&)>;
    Server() = default;
    ~Server() { stop(); }
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    /// Throws an Error when the port is taken. `limit`: connections at the same time.
    void start(u16 port, int limit, Handler handler);
    void stop();
    bool running() const { return thread_.joinable(); }
    u16 port() const { return port_; }
    int connections() const { return active_; }

private:
    struct Client {
        std::thread thread;
        std::atomic<bool> finished { false };
    };
    void run(int limit);
    Socket listener_;
    std::thread thread_;
    std::atomic<bool> stopping_ { false };
    std::atomic<int> active_ { 0 };
    std::list<std::unique_ptr<Client>> clients_;
    Handler handler_;
    u16 port_ = 0;
};

/// What the servers count for the screen.
struct Traffic {
    std::atomic<u64> bytes { 0 }, files { 0 };
    void busyWith(const std::string& name);
    std::string current() const;
private:
    mutable std::mutex mutex_;
    std::string current_;
};

/// Sends a part of a file. Throws an Error if reading fails: the receiver then sees a transfer
/// that is cut off, not one that looks complete.
void sendFile(Socket& socket, const NodePtr& file, u64 offset, u64 size, Traffic& traffic);

} // namespace yadt
