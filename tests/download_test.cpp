// SPDX-License-Identifier: GPL-3.0-or-later
//
// Downloads and bookmarks, with servers in here that do what real ones do, also the bad things.
//
//   download_test <folder>                    used as a made-up SD card
//   download_test <folder> <link> <SHA-256>   one real download from the internet
#include "sample.hpp"

#include "../source/core/bookmark_server.hpp"
#include "../source/core/download.hpp"
#include "../source/core/link.hpp"
#include "../source/core/lookup.hpp"
#include "../source/core/output.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cstdio>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <netdb.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

using namespace yadt;

static std::atomic<int> failed { 0 };
#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            failed++;                                                        \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);       \
        }                                                                    \
    } while (0)

static std::string card; ///< The folder for the files.

static std::string textOf(const std::string& path)
{
    std::stringstream text;
    text << std::ifstream(path, std::ios::binary).rdbuf();
    return text.str();
}
static std::vector<std::string> filesIn(const std::string& folder)
{
    std::vector<std::string> names;
    if (DIR* dir = opendir(folder.c_str())) {
        while (const dirent* entry = readdir(dir))
            if (entry->d_name[0] != '.')
                names.push_back(entry->d_name);
        closedir(dir);
    }
    std::sort(names.begin(), names.end());
    return names;
}
/// What an Error says; empty: there was none.
template <typename Work>
static std::string errorOf(const Work& work)
{
    try {
        work();
    } catch (const Error& error) {
        return error.what();
    }
    return "";
}
static bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// Links

static void links()
{
    const auto same = [](const std::string& from, const std::string& to) {
        const std::string text = readLink(from).text();
        if (text != to)
            std::printf("%s became %s\n", from.c_str(), text.c_str());
        return text == to;
    };
    CHECK(same("https://Example.com/a/b.zip?x=1#part", "https://example.com/a/b.zip?x=1"));
    CHECK(same("  github.com/a/b\n", "https://github.com/a/b"));
    CHECK(same("http://example.com:80", "http://example.com/"));
    CHECK(same("HTTPS://example.com:443/", "https://example.com/"));
    CHECK(same("https://example.com:8443?q", "https://example.com:8443/?q"));
    CHECK(same("192.168.1.5:8000/a file.nro", "http://192.168.1.5:8000/a%20file.nro"));
    CHECK(same("https://192.168.1.5/", "https://192.168.1.5/"));
    CHECK(same("https://a.b/\xc3\xa9%20x\"y\r\nHost: z", "https://a.b/%C3%A9%20x%22y%0D%0AHost:%20z"));
    CHECK(same("https://a.b/c/./d/../e/..", "https://a.b/c/"));
    CHECK(same("https://a.b/../../c", "https://a.b/c"));
    CHECK(same("https://a.b//c//", "https://a.b//c//"));
    CHECK(same("https://a.b./?u=https://c.d/../e", "https://a.b/?u=https://c.d/../e"));
    CHECK(same("a.b/?u=https://c.d/", "https://a.b/?u=https://c.d/"));
    for (const char* wrong : { "", "  ", "https://", "https:///a", "ftp://a.b/c", "magnet:?xt=urn", "https://user:pw@a.b/", "https://[::1]/", "https://a b.c/", "https://a.b:0/",
             "https://a.b:99999/", "https://a.b:x/", "https://a..b/", "https://.a/", "https://b\xc3\xbc.de/", "https://a.b\r\nX: y/" })
        CHECK(!errorOf([&] { readLink(wrong); }).empty());

    const Link from = readLink("https://a.b:81/c/d/e?f=/g/");
    const auto leads = [&from](const std::string& to) { return follow(from, to).text(); };
    CHECK(leads("http://x.y/z") == "http://x.y/z");
    CHECK(leads("//x.y/z") == "https://x.y/z");
    CHECK(leads("/z?q") == "https://a.b:81/z?q");
    CHECK(leads("z/../y") == "https://a.b:81/c/d/y");
    CHECK(leads("../z") == "https://a.b:81/c/z");
    CHECK(leads("?q") == "https://a.b:81/c/d/e?q");
    CHECK(leads("") == from.text());
    CHECK(leads("z?u=http://k/") == "https://a.b:81/c/d/z?u=http://k/");
    CHECK(has(errorOf([&] { leads("itms-apps://x"); }), "itms-apps"));

    CHECK(nameInLink(readLink("https://a.b/c/My%20File.zip?x=/y.z")) == "My File.zip");
    CHECK(nameInLink(readLink("https://a.b/c/")).empty());
    CHECK(nameInHeader("attachment; filename=\"a; b \\\"c\\\".zip\"; size=3") == "a; b \"c\".zip");
    CHECK(nameInHeader("attachment; filename=x.zip; filename*=UTF-8''%E3%82%AB%3B.zip") == "\xe3\x82\xab;.zip");
    CHECK(nameInHeader("attachment; filename*=iso-8859-1'en'%E9.zip") == "\xc3\xa9.zip");
    CHECK(nameInHeader("attachment;FileName = x.nro ;y") == "x.nro");
    CHECK(nameInHeader("attachment; filename=\"../../atmosphere/x.nro\"") == "x.nro");
    CHECK(nameInHeader("attachment; filename=\"C:\\temp\\x.nro\"") == "x.nro");
    CHECK(nameInHeader("attachment; filename*=UTF-8''..%2F..%2Fx.nro") == "x.nro");
    for (const char* none : { "", "attachment", "inline;", "attachment; filename", "attachment; filename=", "attachment; filename=\"", ";;;=;", "attachment; filename*=x" })
        CHECK(nameInHeader(none).empty());

    CHECK(nameForCard("a.tar.gz") == "a.tar.gz");
    CHECK(nameForCard("\xe3\x82\xab.zip") == "Download.zip");
    CHECK(nameForCard("Pok\xc3\xa9mon?.nro") == "Pokemon_.nro");
    CHECK(nameForCard("..") == "Download");
    CHECK(nameForCard("") == "Download");
    CHECK(nameForCard(".nro") == ".nro" || nameForCard(".nro") == "Download.nro");
    const std::string longName = nameForCard(std::string(300, 'x') + ".tar.gz");
    CHECK(longName.size() <= 120 && longName.size() > 100 && longName.substr(longName.size() - 7) == ".tar.gz");

    const std::string folder = card + "/names";
    makeFolders(folder);
    CHECK(freeName(folder, "a.tar.gz") == "a.tar.gz");
    std::ofstream(folder + "/a.tar.gz") << "x";
    CHECK(freeName(folder, "a.tar.gz") == "a (2).tar.gz");
    std::ofstream(folder + "/a (2).tar.gz") << "x";
    std::ofstream(folder + "/b.00") << "x";
    CHECK(freeName(folder, "a.tar.gz") == "a (3).tar.gz");
    CHECK(freeName(folder, "b") == "b (2)");
}

// Name lookup

/// A name server on one of this computer's own addresses.
class NameServer {
public:
    /// Gives the answer to a question; none: says nothing.
    using Reply = std::function<std::vector<Bytes>(const Bytes& question)>;
    NameServer(const char* address, u16& port, Reply reply) : reply_(std::move(reply))
    {
        file_ = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in at = {};
        at.sin_family = AF_INET;
        at.sin_port = htons(port);
        inet_pton(AF_INET, address, &at.sin_addr);
        address_ = at.sin_addr.s_addr;
        CHECK(!bind(file_, reinterpret_cast<sockaddr*>(&at), sizeof(at)));
        socklen_t size = sizeof(at);
        getsockname(file_, reinterpret_cast<sockaddr*>(&at), &size);
        port = ntohs(at.sin_port);
        const timeval wait = { 0, 50000 };
        setsockopt(file_, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
        thread_ = std::thread([this] {
            while (!stop_) {
                Bytes data(1500);
                sockaddr_in from = {};
                socklen_t size = sizeof(from);
                const ssize_t count = recvfrom(file_, data.data(), data.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
                if (count <= 0)
                    continue;
                data.resize(count);
                asked++;
                for (const auto& answer : reply_(data))
                    sendto(file_, answer.data(), answer.size(), 0, reinterpret_cast<sockaddr*>(&from), size);
            }
        });
    }
    ~NameServer()
    {
        stop_ = true;
        thread_.join();
        close(file_);
    }
    u32 address() const { return address_; }
    std::atomic<int> asked { 0 };
private:
    Reply reply_;
    int file_;
    u32 address_;
    std::atomic<bool> stop_ { false };
    std::thread thread_;
};

/// An answer with these records: type and content.
static Bytes answerTo(Bytes question, int result, const std::vector<std::pair<u16, Bytes>>& records)
{
    question[2] = 0x81;
    question[3] = static_cast<u8>(0x80 | result);
    question[7] = static_cast<u8>(records.size());
    for (const auto& record : records) {
        question.insert(question.end(), { 0xc0, 12, static_cast<u8>(record.first >> 8), static_cast<u8>(record.first), 0, 1, 0, 0, 0, 60,
                                            static_cast<u8>(record.second.size() >> 8), static_cast<u8>(record.second.size()) });
        question.insert(question.end(), record.second.begin(), record.second.end());
    }
    return question;
}

static void names()
{
    CHECK(addressText(addressIn("192.168.1.20")) == "192.168.1.20");
    for (const char* wrong : { "", "1.2.3", "1.2.3.4.5", "1.2.3.256", "a.b.c.d", "1..2.3", "1.2.3.", "1.2.3.4x", "1234.1.1.1" })
        CHECK(!addressIn(wrong));

    u16 port = 0;
    NameServer silent("127.0.0.2", port, [](const Bytes&) { return std::vector<Bytes>(); });
    NameServer broken("127.0.0.3", port, [](const Bytes& question) { return std::vector<Bytes> { answerTo(question, 2, {}) }; });
    NameServer good("127.0.0.4", port, [](const Bytes& question) {
        const std::string name(question.begin() + 13, question.begin() + 13 + question[12]);
        if (name == "nobody")
            return std::vector<Bytes> { answerTo(question, 3, {}) };
        if (name == "blocked")
            return std::vector<Bytes> { answerTo(question, 0, { { 1, { 0, 0, 0, 0 } } }) };
        if (name == "new")
            return std::vector<Bytes> { answerTo(question, 0, { { 28, Bytes(16) } }) };
        if (name == "short") { // Cut off in the middle of a record.
            Bytes answer = answerTo(question, 0, { { 1, { 1, 2, 3, 4 } }, { 1, { 5, 6, 7, 8 } } });
            answer.resize(answer.size() - 2);
            return std::vector<Bytes> { answer };
        }
        Bytes other = answerTo(question, 0, { { 1, { 6, 6, 6, 6 } } }), nonsense = { 1, 2, 3 }, question2 = other;
        other[0] ^= 1;        // For another question.
        question2[13] ^= 1;   // With the right number, about another name.
        return std::vector<Bytes> { other, nonsense, answerTo(question, 0, { { 5, { 1, 'x', 0 } }, { 1, { 1, 2, 3, 4 } }, { 1, { 5, 6, 7, 8 } } }) };
    });
    const auto ask = [&](const std::string& host, std::vector<u32> servers) {
        std::string text;
        for (const u32 address : lookUp(host, servers, nullptr, port))
            text += addressText(address) + " ";
        return text;
    };
    CHECK(ask("a.example.com", { good.address() }) == "1.2.3.4 5.6.7.8 ");
    CHECK(ask("a.example.com", { silent.address(), good.address() }) == "1.2.3.4 5.6.7.8 ");
    CHECK(ask("a.example.com", { broken.address(), good.address() }) == "1.2.3.4 5.6.7.8 ");
    CHECK(ask("short.example.com", { good.address() }) == "1.2.3.4 ");
    CHECK(has(errorOf([&] { ask("nobody.example.com", { good.address() }); }), "no server with the name"));
    CHECK(has(errorOf([&] { ask("blocked.example.com", { good.address() }); }), "blocks"));
    CHECK(has(errorOf([&] { ask("new.example.com", { good.address() }); }), "IPv6"));
    CHECK(!errorOf([&] { ask(std::string(70, 'x') + ".com", { good.address() }); }).empty());
    try {
        ask("a.example.com", { broken.address() });
        CHECK(!"an answer");
    } catch (const NoAnswer&) {
    }
    CHECK(broken.asked == 4);
    try {
        lookUp("a.example.com", {}, nullptr, port);
        CHECK(!"an answer");
    } catch (const NoAnswer&) {
    }
    std::atomic<bool> stop { false };
    std::thread stopper([&stop] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        stop = true;
    });
    const auto before = std::chrono::steady_clock::now();
    try {
        lookUp("a.example.com", { silent.address() }, &stop, port);
        CHECK(!"stopped");
    } catch (const Cancelled&) {
    }
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(600));
    stopper.join();
}

// Bookmarks

static void bookmarkFile()
{
    const std::string path = card + "/marks/bookmarks.txt";
    makeFolders(card + "/marks");
    Bookmarks marks(path);
    marks.load();
    CHECK(marks.list().empty() && marks.text().empty());
    marks.add({ " https://a.b/c d ", "  My\nname  " });
    marks.add({ "e.f/g", "" });
    CHECK(textOf(path) == "# YADT's bookmarks. One in each line: the link, a space, and a name if you like.\nhttps://a.b/c%20d My name\ne.f/g\n");
    CHECK(marks.list()[0].title() == "My name" && marks.list()[1].title() == "e.f/g" && Bookmark({ "https://x/y", "" }).title() == "x/y");

    // As an editor on a PC writes it.
    std::ofstream(path, std::ios::binary) << "\xef\xbb\xbf# mine\r\n\r\nhttps://a.b/1\tOne  two \r\n  # not now https://a.b/2\r\nhttps://a.b/3";
    unsigned version = marks.version();
    marks.load();
    CHECK(marks.version() != version);
    auto list = marks.list();
    CHECK(list.size() == 2 && list[0].link == "https://a.b/1" && list[0].name == "One two" && list[1].link == "https://a.b/3" && list[1].name.empty());
    version = marks.version();
    marks.change(1, { "https://a.b/4", "Four" });
    CHECK(marks.version() != version);
    marks.add({ "https://a.b/5", "" });
    marks.remove(0);
    CHECK(textOf(path) == "# mine\n\n  # not now https://a.b/2\nhttps://a.b/4 Four\nhttps://a.b/5\n");
    CHECK(!errorOf([&] { marks.remove(2); }).empty() && !errorOf([&] { marks.change(2, { "x", "" }); }).empty());
    CHECK(!errorOf([&] { marks.add({ " ", "x" }); }).empty() && !errorOf([&] { marks.add({ "#x", "" }); }).empty());
    CHECK(marks.list().size() == 2);

    // The power went out between deleting the old one and giving the new one its name.
    rename(path.c_str(), (path + ".part").c_str());
    marks.load();
    CHECK(marks.list().size() == 2);
    marks.setText("https://a.b/6\n");
    CHECK(textOf(path) == "https://a.b/6\n" && filesIn(card + "/marks").size() == 1);

    // Where nothing can be written, nothing changes.
    Bookmarks nowhere(card + "/none/bookmarks.txt");
    nowhere.load();
    version = nowhere.version();
    CHECK(!errorOf([&] { nowhere.add({ "https://a.b/", "" }); }).empty());
    CHECK(nowhere.list().empty() && nowhere.version() == version);
}

static std::string talk(u16 port, const std::string& request)
{
    Socket socket = Socket::connect(htonl(INADDR_LOOPBACK), port, nullptr, 5);
    socket.send(request);
    std::string answer;
    char data[4096];
    try {
        while (const std::size_t count = socket.receiveSome(data, sizeof(data)))
            answer.append(data, count);
    } catch (const Error&) { // It may not wait for the end of a request that it refuses.
    }
    return answer;
}

static void bookmarkPage()
{
    makeFolders(card + "/page");
    Bookmarks marks(card + "/page/bookmarks.txt");
    marks.add({ "https://a.b/?c=1&d=2", "</textarea><b>" });
    BookmarkServer server;
    server.start(marks, "123456", 0);
    const std::string end = " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n";
    const auto put = [&](const std::string& path, const std::string& body, const std::string& more = "X-YADT: 1\r\n") {
        return talk(server.port(), "PUT " + path + end + more + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    };
    CHECK(has(talk(server.port(), "GET /" + end + "\r\n"), "Code on the console"));
    CHECK(has(talk(server.port(), "GET /654321/" + end + "\r\n"), " 403 "));
    const std::string page = talk(server.port(), "GET /123456/" + end + "\r\n");
    CHECK(has(page, " 200 ") && has(page, "https://a.b/?c=1&amp;d=2 &lt;/textarea&gt;&lt;b&gt;\n</textarea>") && has(page, "/123456/api/bookmarks?was="));
    const std::string was = page.substr(page.find("let was=\"") + 9, 16);
    CHECK(has(put("/api/bookmarks?was=" + was, "x"), " 403 ") && has(put("/123456/api/bookmarks?was=" + was, "x", ""), " 403 "));
    CHECK(has(put("/123456/api/other", "x"), " 400 ") && has(put("/123456/x", "x"), " 403 "));
    CHECK(marks.list().size() == 1);
    const std::string answer = put("/123456/api/bookmarks?was=" + was, "https://a.b/1 \"One\"\nhttps://a.b/2\n");
    CHECK(has(answer, " 200 ") && has(answer, "\"text\":\"https://a.b/1 \\\"One\\\"\\u000ahttps://a.b/2\\u000a\""));
    CHECK(marks.list().size() == 2 && marks.list()[0].name == "\"One\"");
    CHECK(has(put("/123456/api/bookmarks?was=" + was, "https://old/\n"), "have changed since")); // A page that was open all the time.
    CHECK(marks.list().size() == 2);
    const std::string now = answer.substr(answer.find("\"was\":\"") + 7, 16);
    CHECK(has(put("/123456/api/bookmarks?was=" + now, ""), " 200 ") && marks.list().empty());
}

// Web servers

/// A key and a certificate, signed by another one or by itself.
struct Identity {
    mbedtls_pk_context key;
    mbedtls_x509_crt certificate;
    std::string pem;

    Identity(const std::string& name, const Identity* by, s64 from, s64 to, bool isAuthority)
    {
        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context numbers;
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&numbers);
        mbedtls_ctr_drbg_seed(&numbers, mbedtls_entropy_func, &entropy, nullptr, 0);
        mbedtls_pk_init(&key);
        mbedtls_x509_crt_init(&certificate);
        mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
        mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, &numbers);

        mbedtls_x509write_cert out;
        mbedtls_x509write_crt_init(&out);
        mbedtls_x509write_crt_set_version(&out, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&out, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&out, &key);
        mbedtls_x509write_crt_set_issuer_key(&out, by ? const_cast<mbedtls_pk_context*>(&by->key) : &key);
        mbedtls_x509write_crt_set_subject_name(&out, ("CN=" + name).c_str());
        mbedtls_x509write_crt_set_issuer_name(&out, by ? "CN=Test Authority" : ("CN=" + name).c_str());
        mbedtls_mpi serial;
        mbedtls_mpi_init(&serial);
        mbedtls_mpi_lset(&serial, by ? 2 : 1);
        mbedtls_x509write_crt_set_serial(&out, &serial);
        const auto date = [](s64 days) {
            const std::time_t time = std::time(nullptr) + days * 86400;
            char text[16];
            std::strftime(text, sizeof(text), "%Y%m%d%H%M%S", std::gmtime(&time));
            return std::string(text);
        };
        mbedtls_x509write_crt_set_validity(&out, date(from).c_str(), date(to).c_str());
        mbedtls_x509write_crt_set_basic_constraints(&out, isAuthority, -1);
        unsigned char text[4096];
        CHECK(!mbedtls_x509write_crt_pem(&out, text, sizeof(text), mbedtls_ctr_drbg_random, &numbers));
        pem = reinterpret_cast<char*>(text);
        CHECK(!mbedtls_x509_crt_parse(&certificate, text, pem.size() + 1));
        mbedtls_mpi_free(&serial);
        mbedtls_x509write_crt_free(&out);
        mbedtls_ctr_drbg_free(&numbers);
        mbedtls_entropy_free(&entropy);
    }
    ~Identity()
    {
        mbedtls_pk_free(&key);
        mbedtls_x509_crt_free(&certificate);
    }
};

/// What a browser asked for, and a way to answer. Without an answer the connection closes.
struct Visit {
    std::string path, head;
    std::function<void(const std::string&)> send;
    std::string header(const std::string& name) const
    {
        const std::size_t at = head.find("\r\n" + name + ": ");
        return at == std::string::npos ? "" : head.substr(at + name.size() + 4, head.find("\r\n", at + 2) - at - name.size() - 4);
    }
};
using Answer = std::function<void(const Visit&)>;

class WebServer {
public:
    /// `identity`: who it claims to be, for https. `version`: the only TLS it knows, 1.x.
    WebServer(Answer answer, const Identity* identity = nullptr, int version = 2)
    {
        server_.start(0, 8, [this, answer, identity, version](Socket& socket) {
            visits++;
            if (!identity) {
                serve(answer, [&socket](void* data, std::size_t size) { return socket.receiveSome(data, size); }, [&socket](const std::string& text) { socket.send(text); });
                return;
            }
            mbedtls_ssl_context ssl;
            mbedtls_ssl_config config;
            mbedtls_entropy_context entropy;
            mbedtls_ctr_drbg_context numbers;
            mbedtls_ssl_init(&ssl);
            mbedtls_ssl_config_init(&config);
            mbedtls_entropy_init(&entropy);
            mbedtls_ctr_drbg_init(&numbers);
            mbedtls_ctr_drbg_seed(&numbers, mbedtls_entropy_func, &entropy, nullptr, 0);
            mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
            mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &numbers);
            mbedtls_ssl_conf_min_version(&config, 3, version + 1);
            mbedtls_ssl_conf_max_version(&config, 3, version + 1);
            mbedtls_ssl_conf_own_cert(&config, const_cast<mbedtls_x509_crt*>(&identity->certificate), const_cast<mbedtls_pk_context*>(&identity->key));
            mbedtls_ssl_setup(&ssl, &config);
            mbedtls_ssl_set_bio(&ssl, &socket,
                [](void* to, const unsigned char* data, std::size_t size) {
                    try {
                        static_cast<Socket*>(to)->send(data, size);
                        return static_cast<int>(size);
                    } catch (...) {
                        return -1;
                    }
                },
                [](void* from, unsigned char* data, std::size_t size) {
                    try {
                        return static_cast<int>(static_cast<Socket*>(from)->receiveSome(data, size));
                    } catch (...) {
                        return -1;
                    }
                },
                nullptr);
            if (!mbedtls_ssl_handshake(&ssl)) {
                serve(answer, [&ssl](void* data, std::size_t size) { return static_cast<std::size_t>(std::max(0, mbedtls_ssl_read(&ssl, static_cast<unsigned char*>(data), size))); },
                    [&ssl](const std::string& text) {
                        for (std::size_t at = 0; at < text.size();) {
                            const int count = mbedtls_ssl_write(&ssl, reinterpret_cast<const unsigned char*>(text.data()) + at, text.size() - at);
                            if (count <= 0)
                                return;
                            at += count;
                        }
                    });
                if (sayGoodbye)
                    mbedtls_ssl_close_notify(&ssl);
            }
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&config);
            mbedtls_ctr_drbg_free(&numbers);
            mbedtls_entropy_free(&entropy);
        });
    }
    std::string at(const std::string& path, const std::string& host = "test.example", bool secure = false) const
    {
        return (secure ? "https://" : "http://") + host + ":" + std::to_string(server_.port()) + path;
    }
    std::atomic<int> visits { 0 };
    std::atomic<bool> sayGoodbye { true };
private:
    static void serve(const Answer& answer, const std::function<std::size_t(void*, std::size_t)>& receive, const std::function<void(const std::string&)>& send)
    {
        Visit visit;
        while (visit.head.find("\r\n\r\n") == std::string::npos) {
            char data[2048];
            const std::size_t count = receive(data, sizeof(data));
            if (!count)
                return;
            visit.head.append(data, count);
        }
        const std::size_t start = visit.head.find(' ') + 1;
        visit.path = visit.head.substr(start, visit.head.find(' ', start) - start);
        visit.send = send;
        answer(visit);
    }
    Server server_;
};

static std::string certificates; ///< The file with the one that is trusted.

static DownloadOptions options(const std::string& folder)
{
    DownloadOptions options;
    options.folder = card + "/" + folder;
    options.certificates = certificates;
    options.lookUp = [](const std::string& host, const std::atomic<bool>*) {
        if (host == "nobody.example")
            throw Error("There is no server with the name " + host);
        return std::vector<u32> { htonl(INADDR_LOOPBACK) };
    };
    options.pause = 1;
    options.patience = 2;
    return options;
}

static std::string bytes(std::size_t size, u64 seed)
{
    std::string data(size, 0);
    sample::Pattern(seed).read(0, &data[0], size);
    return data;
}

static const std::string Ok = "HTTP/1.1 200 OK\r\n";
static std::string whole(const std::string& data, const std::string& more = "") { return Ok + more + "Content-Length: " + std::to_string(data.size()) + "\r\n\r\n" + data; }

static void downloads()
{
    const std::string data = bytes(700001, 1);
    std::atomic<int> tries { 0 };
    std::string seen;
    WebServer other([&](const Visit& visit) {
        seen = visit.head;
        visit.send(whole(data, "Content-Disposition: attachment; filename=\"from other.bin\"\r\n"));
    });
    WebServer web([&](const Visit& visit) {
        const std::string& path = visit.path;
        const auto redirect = [&visit](const std::string& to, int code = 302, const std::string& more = "") {
            visit.send("HTTP/1.1 " + std::to_string(code) + " Found\r\nContent-Type: text/html\r\nLocation: " + to + "\r\n" + more + "Content-Length: 2\r\n\r\nno");
        };
        if (path == "/a%20file.zip?x=1")
            return visit.send(whole(data));
        if (path == "/chunks.bin") {
            std::string text = "HTTP/1.1 100 Continue\r\n\r\n" + Ok + "transfer-encoding:Chunked\r\n\r\n";
            std::size_t at = 0;
            for (std::size_t size = 1; at < data.size(); size = size * 3 + 1) {
                char head[32];
                const std::size_t count = std::min(size, data.size() - at);
                std::snprintf(head, sizeof(head), at ? "%zx\r\n" : "%zX;extra=1\r\n", count);
                text += head + data.substr(at, count) + "\r\n";
                at += count;
            }
            for (std::size_t i = 0; i < text.size(); i += 65537) // In pieces that have nothing to do with the chunks.
                visit.send(text.substr(i, 65537));
            return visit.send("0\r\nTrailer: x\r\n\r\n");
        }
        if (path == "/half-chunks.bin")
            return visit.send(Ok + "Transfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n");
        if (path == "/until-close.bin")
            return visit.send("HTTP/1.0 200 OK\nServer: old\n\n" + data);
        if (path == "/go")
            return redirect("sub/../go2", 301, "Set-Cookie: id=42; Path=/; HttpOnly\r\n");
        if (path == "/go2") {
            if (visit.header("Cookie") != "id=42")
                return redirect("/go");
            return redirect("//other.example:" + other.at("").substr(other.at("").rfind(':') + 1) + "/x?y", 307);
        }
        if (path == "/circle")
            return redirect("/circle");
        if (path == "/nowhere")
            return redirect("https://nobody.example/");
        if (path == "/page")
            return visit.send(whole("<html>", "Content-Type: text/html; charset=utf-8\r\n"));
        if (path == "/page.html")
            return visit.send(whole("<html>", "Content-Type: text/html\r\n"));
        if (path == "/page-as-file")
            return visit.send(whole("<html>", "Content-Type: text/html\r\nContent-Disposition: attachment; filename=\"../x:y.html\"\r\n"));
        if (path == "/empty.bin")
            return visit.send(whole(""));
        if (path == "/nonsense.bin")
            return visit.send("SSH-2.0-OpenSSH\r\n");
        if (path == "/long-head.bin") {
            std::string text = Ok;
            for (int i = 0; i < 300; i++)
                text += "X: " + std::string(1000, 'x') + "\r\n";
            return visit.send(text + "\r\n");
        }
        if (path == "/wrong-length.bin")
            return visit.send(Ok + "Content-Length: 12x\r\n\r\nhello");
        if (path == "/packed.bin")
            return visit.send(Ok + "Transfer-Encoding: gzip, chunked\r\n\r\n0\r\n\r\n");
        if (path == "/busy.bin")
            return ++tries < 3 ? visit.send("HTTP/1.1 503 Busy\r\nContent-Length: 0\r\n\r\n") : visit.send(whole("ready"));
        if (path == "/always-busy.bin")
            return visit.send("HTTP/1.1 503 Busy\r\nContent-Length: 0\r\n\r\n");
        if (path == "/secret.bin")
            return visit.send("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n");
        if (path == "/late.bin") {
            visit.send(Ok + "Content-Length: 10\r\nETag: \"1\"\r\n\r\nhello");
            return std::this_thread::sleep_for(std::chrono::milliseconds(3000));
        }
        visit.send("HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\nContent-Length: 2\r\n\r\nno");
    });
    Job job;
    const auto get = [&job](const std::string& link, const std::string& folder = "simple") { return download(link, options(folder), job); };
    const std::string folder = card + "/simple/";

    Downloaded file = get(web.at("/a file.zip?x=1"));
    CHECK(file.path == folder + "a file.zip" && file.size == data.size() && !file.encrypted && !file.split && file.server == "test.example");
    CHECK(file.hash == Sha256::of(data.data(), data.size()) && textOf(file.path) == data);
    CHECK(job.done == data.size() && job.total == data.size());
    CHECK(get(web.at("/a file.zip?x=1")).path == folder + "a file (2).zip");
    CHECK(textOf(get(web.at("/chunks.bin")).path) == data);
    CHECK(job.total == 0);
    CHECK(textOf(get(web.at("/until-close.bin")).path) == data);
    file = get(web.at("/go"));
    CHECK(file.path == folder + "from other.bin" && textOf(file.path) == data && file.server == "other.example");
    CHECK(has(seen, "GET /x?y HTTP/1.1\r\nHost: other.example:") && !has(seen, "Cookie") && !has(seen, "YADT") && !has(seen, "Range"));
    CHECK(textOf(get(web.at("/page.html")).path) == "<html>");
    CHECK(get(web.at("/page-as-file")).path == folder + "x -y.html");
    CHECK(textOf(get(web.at("/busy.bin")).path) == "ready" && tries == 3);

    const auto wrong = [&](const std::string& path) { return errorOf([&] { get(web.at(path), "wrong"); }); };
    CHECK(has(wrong("/gone.bin"), "no such file (404)"));
    CHECK(has(wrong("/secret.bin"), "(403)"));
    CHECK(has(wrong("/always-busy.bin"), "(503)"));
    CHECK(has(wrong("/page"), "web page"));
    CHECK(has(wrong("/circle"), "from one address to the next"));
    CHECK(has(wrong("/nowhere"), "no server with the name nobody.example"));
    CHECK(has(wrong("/empty.bin"), "empty"));
    CHECK(has(wrong("/nonsense.bin"), "not a web server"));
    CHECK(has(wrong("/long-head.bin"), "makes no sense"));
    CHECK(has(wrong("/wrong-length.bin"), "makes no sense"));
    CHECK(has(wrong("/packed.bin"), "gzip"));
    CHECK(has(wrong("/half-chunks.bin"), "again and again"));
    CHECK(has(errorOf([&] { get("http://127.0.0.1:1/x", "wrong"); }), "No connection to 127.0.0.1"));
    CHECK(has(errorOf([&] { get("ftp://a.b/c", "wrong"); }), "ftp://"));
    DownloadOptions full = options("wrong");
    full.freeSpace = [&](const std::string&) { return u64(data.size()); };
    CHECK(has(errorOf([&] { download(web.at("/a file.zip?x=1"), full, job); }), "Not enough space"));
    std::ofstream(card + "/a-file") << "x";
    CHECK(!errorOf([&] { get(web.at("/a file.zip?x=1"), "a-file/in"); }).empty());

    // Somebody presses B while nothing comes.
    Job stopped;
    std::thread stopper([&stopped] {
        while (stopped.done < 5)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        stopped.cancel = true;
    });
    const auto before = std::chrono::steady_clock::now();
    try {
        download(web.at("/late.bin"), options("wrong"), stopped);
        CHECK(!"stopped");
    } catch (const Cancelled&) {
    }
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(1000));
    stopper.join();
    CHECK(filesIn(card + "/wrong").empty());
}

/// Connections that break off.
static void breaks()
{
    const std::string data = bytes(9000000, 2), newer = bytes(8000000, 3);
    std::atomic<int> tries { 0 };
    std::vector<std::string> ranges;
    WebServer web([&](const Visit& visit) {
        const int number = ++tries;
        const std::string range = visit.header("Range");
        ranges.push_back(range + (range.empty() ? "" : " if ") + visit.header("If-Range"));
        const std::size_t from = range.empty() ? 0 : std::stoul(range.substr(6));
        const std::string& path = visit.path;
        const auto part = [&](const std::string& of, const std::string& mark, std::size_t count) {
            visit.send((from ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + std::to_string(from) + "-" + std::to_string(of.size() - 1) + "/" + std::to_string(of.size()) + "\r\n" : Ok)
                + mark + "Content-Length: " + std::to_string(of.size() - from) + "\r\n\r\n" + of.substr(from, count));
        };
        if (path == "/go-on.bin") // Every time three more megabytes.
            return part(data, "ETag: \"a\"\r\n", 3000000);
        if (path == "/by-date.bin")
            return part(data, "ETag: W/\"a\"\r\nLast-Modified: Thu, 01 Jan 2026 00:00:00 GMT\r\n", 5000000);
        if (path == "/changes.bin") {
            if (number == 1)
                return part(data, "ETag: \"a\"\r\n", 5000000);
            return visit.send(whole(newer, "ETag: \"b\"\r\n")); // Another file by now, so from its start.
        }
        if (path == "/no-mark.bin")
            return number < 3 ? visit.send(whole(data).substr(0, 4000000)) : visit.send(whole(data));
        if (path == "/no-mark-ever.bin")
            return visit.send(whole(data).substr(0, 4000000));
        if (path == "/wrong-place.bin") {
            if (number == 1)
                return part(data, "ETag: \"a\"\r\n", 5000000);
            return visit.send("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 0-8999999/9000000\r\nContent-Length: 9000000\r\n\r\n" + data);
        }
        if (path == "/shorter.bin") {
            if (number == 1)
                return part(data, "ETag: \"a\"\r\n", 5000000);
            return range.empty() ? visit.send(whole(newer)) : visit.send("HTTP/1.1 416 No\r\nContent-Range: bytes */8000000\r\nContent-Length: 0\r\n\r\n");
        }
        if (path == "/dies.bin" && number == 1)
            return part(data, "ETag: \"a\"\r\n", 5000000);
    });
    const auto get = [&](const std::string& path) {
        tries = 0;
        ranges.clear();
        Job job;
        return textOf(download(web.at(path), options("breaks"), job).path);
    };
    CHECK(get("/go-on.bin") == data && tries == 3 && ranges == (std::vector<std::string> { "", "bytes=3000000- if \"a\"", "bytes=6000000- if \"a\"" }));
    CHECK(get("/by-date.bin") == data && tries == 2 && ranges[1] == "bytes=5000000- if Thu, 01 Jan 2026 00:00:00 GMT");
    CHECK(get("/changes.bin") == newer && tries == 2);
    CHECK(get("/no-mark.bin") == data && tries == 3 && ranges[2].empty());
    CHECK(get("/shorter.bin") == newer && tries == 3);
    const auto done = filesIn(card + "/breaks");
    CHECK(done.size() == 5);
    CHECK(has(errorOf([&] { get("/no-mark-ever.bin"); }), "again and again") && tries == 5);
    CHECK(has(errorOf([&] { get("/wrong-place.bin"); }), "cannot go on") && tries == 2);
    const std::string dead = errorOf([&] { get("/dies.bin"); });
    CHECK(has(dead, "4.8 MB of 8.6 MB had arrived") || has(dead, "5.0 MB of 9.0 MB had arrived"));
    CHECK(tries == 9);
    CHECK(filesIn(card + "/breaks") == done);
}

static void encryption()
{
    const std::string data = bytes(5000000, 4);
    const Identity authority("Test Authority", nullptr, -10, 10, true), stranger("Test Authority", nullptr, -10, 10, true);
    const Identity good("test.example", &authority, -5, 5, false), wrongName("other.example", &authority, -5, 5, false), old("test.example", &authority, -5, -1, false),
        early("test.example", &authority, 1, 5, false), unknown("test.example", &stranger, -5, 5, false), self("test.example", nullptr, -5, 5, false);
    certificates = card + "/trusted.pem";
    std::ofstream(certificates) << "# Comment\n" << authority.pem;

    std::atomic<int> answered { 0 };
    const Answer answer = [&](const Visit& visit) {
        answered++;
        if (visit.path == "/cut.bin")
            return visit.send(Ok + "\r\n" + data.substr(0, 100000));
        visit.send(whole(data));
    };
    Job job;
    const auto get = [&](const WebServer& server, const std::string& path = "/secure.bin") { return download(server.at(path, "test.example", true), options("tls"), job); };
    const WebServer web(answer, &good);
    const Downloaded file = get(web);
    CHECK(textOf(file.path) == data && file.encrypted && answered == 1);
    WebServer plain([&](const Visit& visit) { visit.send("HTTP/1.1 302 Found\r\nLocation: " + web.at("/from-plain.bin", "test.example", true) + "\r\n\r\n"); });
    CHECK(!download(plain.at("/"), options("tls"), job).encrypted);
    answered = 0;

    const auto refused = [&](const Identity& identity, const std::string& why) {
        const WebServer server(answer, &identity);
        const std::string error = errorOf([&] { get(server); });
        if (!has(error, why) || server.visits != 1)
            std::printf("%d visits: %s\n", server.visits.load(), error.c_str());
        return has(error, why) && server.visits == 1;
    };
    CHECK(refused(wrongName, "not test.example"));
    CHECK(refused(old, "not valid any more"));
    CHECK(refused(early, "not valid yet"));
    CHECK(refused(unknown, "vouches"));
    CHECK(refused(self, "vouches"));
#if MBEDTLS_VERSION_MAJOR == 2 // Newer ones cannot play a server as old as that.
    const WebServer ancient(answer, &good, 1);
    CHECK(has(errorOf([&] { get(ancient); }), "no encryption in common"));
#endif
    DownloadOptions hasty = options("tls");
    hasty.patience = 1;
    CHECK(has(errorOf([&] { download(plain.at("/").replace(0, 4, "https"), hasty, job); }), "test.example"));
    CHECK(!answered);

    // The end of a file of unknown size counts only if the server itself says so.
    CHECK(textOf(get(web, "/cut.bin").path) == data.substr(0, 100000));
    WebServer cut(answer, &good);
    cut.sayGoodbye = false;
    CHECK(has(errorOf([&] { get(cut, "/cut.bin"); }), "again and again"));
    CHECK(textOf(get(cut, "/known.bin").path) == data);

    DownloadOptions none = options("tls");
    none.certificates = card + "/missing.pem";
    CHECK(has(errorOf([&] { download(web.at("/x", "test.example", true), none, job); }), "trusted certificates"));
    CHECK(filesIn(card + "/tls").size() == 4);
}

/// From the internet, with the certificates that are in the app. `via`: a file that has an address of this computer
/// for each server, for a network that lets nothing else through.
static int real(const std::string& link, const std::string& expected, const char* via)
{
    DownloadOptions options;
    options.folder = card + "/real";
    options.certificates = std::getenv("CERTIFICATES") ? std::getenv("CERTIFICATES") : "../resources/certificates.pem";
    options.lookUp = [via](const std::string& host, const std::atomic<bool>*) {
        std::vector<u32> addresses;
        if (via) {
            std::ofstream(via, std::ios::app) << host << "\n";
            const std::string text = textOf(via);
            addresses.push_back(htonl(0x7f000100 + static_cast<u32>(std::count(text.begin(), text.end(), '\n'))));
            return addresses;
        }
        addrinfo hints = {}, *found = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (!getaddrinfo(host.c_str(), nullptr, &hints, &found))
            for (const addrinfo* one = found; one; one = one->ai_next)
                addresses.push_back(reinterpret_cast<const sockaddr_in*>(one->ai_addr)->sin_addr.s_addr);
        if (found)
            freeaddrinfo(found);
        if (addresses.empty())
            throw NoAnswer("No address for " + host);
        return addresses;
    };
    Job job;
    try {
        const Downloaded file = download(link, options, job);
        const std::string hash = hex(file.hash.data(), file.hash.size());
        std::printf("%s, %s, from %s, SHA-256 %s\n", file.path.c_str(), sizeText(file.size).c_str(), file.server.c_str(), hash.c_str());
        if (!expected.empty() && lowerCase(hash) != lowerCase(expected)) {
            std::printf("FAILED: expected %s\n", expected.c_str());
            return 1;
        }
    } catch (const Error& error) {
        std::printf("FAILED: %s\n", error.what());
        return 1;
    }
    return 0;
}

int main(int count, char** arguments)
{
    if (count < 2)
        return 2;
    card = arguments[1];
    removeAll(card);
    makeFolders(card);
    if (count > 2)
        return real(arguments[2], count > 3 ? arguments[3] : "", std::getenv("VIA"));
    const std::pair<const char*, void (*)()> parts[] = { { "links", links }, { "names", names }, { "bookmarks", bookmarkFile }, { "page", bookmarkPage },
        { "downloads", downloads }, { "breaks", breaks }, { "encryption", encryption } };
    std::vector<std::thread> threads; // They mostly wait, each in a folder of its own.
    for (const auto& part : parts)
        threads.emplace_back([part] {
            const auto before = std::chrono::steady_clock::now();
            part.second();
            std::printf("%-10s %.1f s\n", part.first, std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count());
        });
    for (auto& thread : threads)
        thread.join();
    if (!failed)
        std::printf("downloads and bookmarks: all good\n");
    return failed ? 1 : 0;
}
