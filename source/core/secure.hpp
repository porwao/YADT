// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "net.hpp"

namespace yadt {

/// A server could not prove that it is the one it was asked to be.
struct NotTrusted : Error {
    using Error::Error;
};

/// Who may vouch for servers: a file with their certificates, such as Mozilla's list.
class Trust {
public:
    explicit Trust(const std::string& file);
    ~Trust();
private:
    friend class SecureSocket;
    struct Inside;
    std::unique_ptr<Inside> inside_;
};

/// An encrypted connection (TLS 1.2), by mbedTLS.
class SecureSocket {
public:
    /// Takes over a connection to `host` and checks whether it really is that. Throws NotTrusted if not. `trust` has to
    /// stay as long as this.
    SecureSocket(Socket socket, const std::string& host, const Trust& trust);
    ~SecureSocket();
    void send(const void* data, std::size_t size);
    /// Receives up to `size` bytes; 0 at the end, which the other side has to confirm.
    std::size_t receiveSome(void* data, std::size_t size);
private:
    struct Inside;
    std::unique_ptr<Inside> inside_;
};

} // namespace yadt
