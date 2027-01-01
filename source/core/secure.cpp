// SPDX-License-Identifier: GPL-3.0-or-later
#include "secure.hpp"

#include "log.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <random>
#include <sstream>
#include <utility>

#ifdef __SWITCH__
extern "C" {
#include <switch/kernel/random.h>
}
#endif

namespace yadt {

struct Trust::Inside {
    mbedtls_x509_crt certificates;
    Inside() { mbedtls_x509_crt_init(&certificates); }
    ~Inside() { mbedtls_x509_crt_free(&certificates); }
};

Trust::Trust(const std::string& path) : inside_(std::make_unique<Inside>())
{
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    const std::string pem = text.str();
    // It can have some of a kind that mbedTLS does not know; those are left out.
    const int left = mbedtls_x509_crt_parse(&inside_->certificates, reinterpret_cast<const unsigned char*>(pem.c_str()), pem.size() + 1);
    if (left < 0 || !inside_->certificates.raw.len)
        throw Error("The list of trusted certificates cannot be read");
}

Trust::~Trust() = default;

namespace {

std::string codeText(int code)
{
    char text[16];
    std::snprintf(text, sizeof(text), "-0x%04X", static_cast<unsigned>(-code));
    return text;
}

/// True random numbers, to start mbedTLS's generator with.
int startNumbers(void*, unsigned char* out, std::size_t size)
{
#ifdef __SWITCH__
    randomGet(out, size);
#else
    std::random_device random;
    for (std::size_t i = 0; i < size; i++)
        out[i] = static_cast<unsigned char>(random());
#endif
    return 0;
}

std::string today()
{
    const std::time_t now = std::time(nullptr);
    char text[32] = "";
    if (const std::tm* date = std::gmtime(&now))
        std::strftime(text, sizeof(text), "%Y-%m-%d", date);
    return text;
}

/// Why a certificate does not count.
std::string problemWith(u32 flags, const std::string& host)
{
    if (flags & MBEDTLS_X509_BADCERT_CN_MISMATCH)
        return "The server that answered is not " + host + ". Its certificate is for another name.";
    if (flags & (MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE))
        return "The certificate of " + host + " is not valid " + (flags & MBEDTLS_X509_BADCERT_FUTURE ? "yet" : "any more") + ". For the console it is " + today()
            + ". If that is wrong, set the date in the console's settings.";
    if (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
        return "Nobody that YADT knows vouches for the server " + host + ". It could be someone else who only claims to be it.";
    return "The certificate of " + host + " does not count (" + std::to_string(flags) + ").";
}

/// What browsers offer for TLS 1.2. The first ones are the fastest here.
const int Ciphers[] = {
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
    MBEDTLS_TLS_DHE_RSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_DHE_RSA_WITH_AES_256_GCM_SHA384,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA,
    MBEDTLS_TLS_RSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_RSA_WITH_AES_256_GCM_SHA384,
    0,
};
const char* Protocols[] = { "http/1.1", nullptr };

} // namespace

struct SecureSocket::Inside {
    Socket socket;
    std::exception_ptr error; ///< An exception cannot pass through mbedTLS, which is C.
    Bytes waiting = Bytes(0x10000); ///< It asks for a few bytes at a time, and each call to the system takes time.
    std::size_t at = 0, end = 0;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_ctr_drbg_context numbers;

    explicit Inside(Socket given) : socket(std::move(given))
    {
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&config);
        mbedtls_ctr_drbg_init(&numbers);
    }
    ~Inside()
    {
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&config);
        mbedtls_ctr_drbg_free(&numbers);
    }
    static int send(void* self, const unsigned char* data, std::size_t size)
    {
        auto& inside = *static_cast<Inside*>(self);
        try {
            inside.socket.send(data, size);
            return static_cast<int>(size);
        } catch (...) {
            inside.error = std::current_exception();
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
    }
    static int receive(void* self, unsigned char* data, std::size_t size)
    {
        auto& inside = *static_cast<Inside*>(self);
        try {
            if (inside.at == inside.end) {
                inside.at = 0;
                inside.end = inside.socket.receiveSome(inside.waiting.data(), inside.waiting.size());
            }
            const std::size_t count = std::min(size, inside.end - inside.at);
            std::memcpy(data, &inside.waiting[inside.at], count);
            inside.at += count;
            return static_cast<int>(count);
        } catch (...) {
            inside.error = std::current_exception();
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
    }
    /// Throws what went wrong in the connection below, if it was that.
    void rethrow()
    {
        if (error)
            std::rethrow_exception(std::exchange(error, nullptr));
    }
};

SecureSocket::SecureSocket(Socket given, const std::string& host, const Trust& trust) : inside_(std::make_unique<Inside>(std::move(given)))
{
    auto& in = *inside_;
    const auto need = [](int result) {
        if (result)
            throw Error("The encryption does not work here: " + codeText(result));
    };
    // The start can be the same again when YADT is opened twice, the time is not.
    const auto time = std::chrono::steady_clock::now().time_since_epoch().count() ^ static_cast<s64>(std::time(nullptr)) << 20;
    need(mbedtls_ctr_drbg_seed(&in.numbers, startNumbers, nullptr, reinterpret_cast<const unsigned char*>(&time), sizeof(time)));
    need(mbedtls_ssl_config_defaults(&in.config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT));
    mbedtls_ssl_conf_rng(&in.config, mbedtls_ctr_drbg_random, &in.numbers);
    // TLS 1.2. The console's Mbed TLS knows nothing newer, and newer ones need more set up for that.
    mbedtls_ssl_conf_min_version(&in.config, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
    mbedtls_ssl_conf_max_version(&in.config, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
    mbedtls_ssl_conf_ciphersuites(&in.config, Ciphers);
    mbedtls_ssl_conf_authmode(&in.config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&in.config, &trust.inside_->certificates, nullptr);
    need(mbedtls_ssl_conf_alpn_protocols(&in.config, Protocols));
    need(mbedtls_ssl_setup(&in.ssl, &in.config));
    need(mbedtls_ssl_set_hostname(&in.ssl, host.c_str()));
    mbedtls_ssl_set_bio(&in.ssl, &in, Inside::send, Inside::receive, nullptr);

    int result;
    while ((result = mbedtls_ssl_handshake(&in.ssl)) == MBEDTLS_ERR_SSL_WANT_READ || result == MBEDTLS_ERR_SSL_WANT_WRITE)
        ;
    if (!result)
        return;
    in.rethrow();
    logLine("TLS with " + host + ": " + codeText(result));
    if (result == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED)
        throw NotTrusted(problemWith(mbedtls_ssl_get_verify_result(&in.ssl), host) + " Nothing was downloaded.");
    if (result == MBEDTLS_ERR_SSL_CONN_EOF)
        throw Error("The server " + host + " closed the connection");
    throw NotTrusted("YADT and the server " + host + " know no encryption in common (" + codeText(result) + ").");
}

SecureSocket::~SecureSocket() = default;

void SecureSocket::send(const void* data, std::size_t size)
{
    const u8* p = static_cast<const u8*>(data);
    while (size) {
        const int count = mbedtls_ssl_write(&inside_->ssl, p, size);
        if (count == MBEDTLS_ERR_SSL_WANT_READ || count == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (count <= 0) {
            inside_->rethrow();
            throw Error("The connection was closed (" + codeText(count) + ")");
        }
        p += count;
        size -= count;
    }
}

std::size_t SecureSocket::receiveSome(void* data, std::size_t size)
{
    while (true) {
        const int count = mbedtls_ssl_read(&inside_->ssl, static_cast<unsigned char*>(data), size);
        if (count == MBEDTLS_ERR_SSL_WANT_READ || count == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (count == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
            return 0;
        if (count <= 0) { // Without a goodbye: somebody may have cut it off.
            inside_->rethrow();
            throw Error("The connection broke off" + (count && count != MBEDTLS_ERR_SSL_CONN_EOF ? " (" + codeText(count) + ")" : std::string()));
        }
        return count;
    }
}

} // namespace yadt
