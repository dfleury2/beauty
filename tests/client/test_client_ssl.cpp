#include <doctest/doctest.h>

#if BEAUTY_ENABLE_OPENSSL

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/asio/ssl.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace asio = boost::asio;

// --------------------------------------------------------------------------
static std::string
certificate_path(const std::string& name)
{
    return std::string(BEAUTY_CLIENT_TEST_CERTIFICATES_DIR) + "/" + name;
}

// --------------------------------------------------------------------------
static beauty::certificates
make_localhost_certificates()
{
    const auto read_file = [](const std::string& name) {
        std::ifstream file(certificate_path(name));

        return std::string{std::istreambuf_iterator<char>(file), {}};
    };

    beauty::certificates certificates;
    certificates.certificat_chain = read_file("localhost.pem");
    certificates.private_key = read_file("localhost_key.pem");

    return certificates;
}

// --------------------------------------------------------------------------
// The server certificate is only valid for "localhost", and is signed by an
// authority which is not one of the system
// --------------------------------------------------------------------------
struct ClientSslFixture
{
    void listen()
    {
        server.add_route("/").get([this](const beauty::request&, beauty::response& response) {
            ++request_count;
            response.body() = "secret";
        });
        server.listen(0, "127.0.0.1");
    }

    void trust_test_authority()
    {
        client_app.client_ssl_context().load_verify_file(certificate_path("authority.pem"));
    }

    // Same result expected from a synchronous and an asynchronous request
    bool is_accepted(const std::string& host)
    {
        constexpr auto timeout = std::chrono::seconds(10);
        const auto url = "https://" + host + ":" + std::to_string(server.port()) + "/";

        const auto [sync_error, sync_response] = client.get_before(timeout, url);

        std::promise<boost::system::error_code> async_result;
        client.get_before(timeout, url, [&](boost::system::error_code ec, beauty::response&&) {
            async_result.set_value(ec);
        });
        const auto async_error = async_result.get_future().get();

        CHECK_EQ(sync_error.failed(), async_error.failed());
        CHECK_NE(sync_error, boost::system::errc::timed_out);

        return !sync_error && sync_response.body() == "secret";
    }

    std::atomic_int request_count = 0;
    beauty::application server_app{make_localhost_certificates()};
    beauty::server server{server_app};
    beauty::application client_app;
    beauty::client client{client_app};
};

// --------------------------------------------------------------------------
// Otherwise anyone on the network could answer in place of the server
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientSslFixture, "HTTPS client refuses a server which is not verified")
{
    listen();

    SUBCASE("Unknown authority") {
        CHECK_FALSE(is_accepted("localhost"));
    }

    SUBCASE("Certificate of another host") {
        trust_test_authority();
        CHECK_FALSE(is_accepted("127.0.0.1"));
    }

    CHECK_EQ(request_count, 0);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientSslFixture, "HTTPS client accepts a verified server")
{
    listen();
    trust_test_authority();

    CHECK(is_accepted("localhost"));
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientSslFixture, "HTTPS client verification can be disabled")
{
    listen();
    client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none);

    CHECK(is_accepted("127.0.0.1"));
}

// --------------------------------------------------------------------------
// The client context is not the server one, but it uses the same certificate
// --------------------------------------------------------------------------
TEST_CASE("HTTPS client sends its own certificate")
{
    beauty::application server_app(make_localhost_certificates());
    server_app.ssl_context().load_verify_file(certificate_path("authority.pem"));
    server_app.ssl_context().set_verify_mode(
        asio::ssl::verify_peer | asio::ssl::verify_fail_if_no_peer_cert);
    beauty::server server(server_app);
    server.add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "secret";
    });
    server.listen(0, "127.0.0.1");
    const auto url = "https://127.0.0.1:" + std::to_string(server.port()) + "/";

    SUBCASE("With a certificate") {
        beauty::application client_app(make_localhost_certificates());
        client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none);
        const auto [ec, response] = beauty::client(client_app).get(url);
        CHECK_FALSE(ec);
        CHECK_EQ(response.body(), "secret");
    }

    SUBCASE("Without certificate") {
        beauty::application client_app;
        client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none);
        const auto [ec, response] = beauty::client(client_app).get(url);
        CHECK(ec);
    }
}

// --------------------------------------------------------------------------
// A peer, outside of beauty, which only knows one TLS version
// --------------------------------------------------------------------------
static void
use_only_tls_version(asio::ssl::context& context, int version)
{
    SSL_CTX_set_min_proto_version(context.native_handle(), version);
    SSL_CTX_set_max_proto_version(context.native_handle(), version);

    // OpenSSL 3 needs it for the versions before TLS 1.2
    SSL_CTX_set_cipher_list(context.native_handle(), "DEFAULT:@SECLEVEL=0");
}

// --------------------------------------------------------------------------
TEST_CASE("TLS versions accepted by the server")
{
    beauty::application server_app(make_localhost_certificates());
    beauty::server server(server_app);
    server.listen(0, "127.0.0.1");

    const auto is_accepted = [&server](int version) {
        asio::io_context ioc;
        asio::ssl::context context{asio::ssl::context::tls_client};
        use_only_tls_version(context, version);
        asio::ssl::stream<asio::ip::tcp::socket> stream(ioc, context);
        stream.next_layer().connect(asio::ip::tcp::endpoint(
            asio::ip::make_address("127.0.0.1"), server.endpoint().port()));

        boost::system::error_code ec;
        stream.handshake(asio::ssl::stream_base::client, ec);

        return !ec;
    };

    CHECK(is_accepted(TLS1_3_VERSION));
    CHECK(is_accepted(TLS1_2_VERSION));
    CHECK_FALSE(is_accepted(TLS1_1_VERSION));
    CHECK_FALSE(is_accepted(TLS1_VERSION));
}

// --------------------------------------------------------------------------
TEST_CASE("TLS versions accepted by the client")
{
    const auto is_accepted = [](int version) {
        constexpr auto timeout = std::chrono::seconds(5);

        asio::io_context ioc;
        asio::ssl::context context{asio::ssl::context::tls_server};
        use_only_tls_version(context, version);
        context.use_certificate_chain_file(certificate_path("localhost.pem"));
        context.use_private_key_file(certificate_path("localhost_key.pem"), asio::ssl::context::pem);
        asio::ip::tcp::acceptor acceptor(ioc, asio::ip::tcp::endpoint(
            asio::ip::make_address("127.0.0.1"), 0));

        // The connection is closed after the handshake, there is no response
        auto handshake_result = std::async(std::launch::async, [&] {
            asio::ssl::stream<asio::ip::tcp::socket> stream(acceptor.accept(), context);
            boost::system::error_code ec;
            stream.handshake(asio::ssl::stream_base::server, ec);

            return ec;
        });

        beauty::application client_app;
        client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none);
        beauty::client(client_app).get_before(timeout,
            "https://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()) + "/");

        return !handshake_result.get();
    };

    CHECK(is_accepted(TLS1_3_VERSION));
    CHECK(is_accepted(TLS1_2_VERSION));
    CHECK_FALSE(is_accepted(TLS1_1_VERSION));
    CHECK_FALSE(is_accepted(TLS1_VERSION));
}

// --------------------------------------------------------------------------
// WebSocket echo server, and a client which records its events
// --------------------------------------------------------------------------
struct WebsocketSslFixture : ClientSslFixture
{
    WebsocketSslFixture()
    {
        beauty::ws_handler echo;
        echo.on_receive = [](const beauty::ws_context& context, const char* data, std::size_t size, bool) {
            if (auto session = context.ws_session.lock()) {
                session->send(context.attributes["token"].as_string() + ":" + std::string(data, size));
            }
        };
        server.add_route("/echo").ws(std::move(echo));
        listen();
    }

    // The handlers use the events: no more call after this
    ~WebsocketSslFixture() { client_app.stop(); }

    void connect(const std::string& host)
    {
        beauty::ws_handler handler;
        handler.on_connect = [this](const beauty::ws_context&) { add_event("connected"); };
        handler.on_receive = [this](const beauty::ws_context&, const char* data, std::size_t size, bool) {
            add_event(std::string(data, size));
        };
        handler.on_error = [this](boost::system::error_code, const char* what) { add_event(what); };
        handler.on_disconnect = [this](const beauty::ws_context&) { add_event("disconnected"); };

        client.ws("wss://" + host + ":" + std::to_string(server.port()) + "/echo?token=abc",
            std::move(handler));
    }

    void add_event(const std::string& event)
    {
        const std::lock_guard lock(mutex);
        events.push_back(event);
        event_added.notify_one();
    }

    // Empty if nothing happens in time
    std::string next_event()
    {
        constexpr auto timeout = std::chrono::seconds(5);

        std::unique_lock lock(mutex);
        if (!event_added.wait_for(lock, timeout, [this] { return !events.empty(); })) {
            return {};
        }

        const auto event = events.front();
        events.pop_front();

        return event;
    }

    std::mutex mutex;
    std::condition_variable event_added;
    std::deque<std::string> events;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketSslFixture, "Secure websocket client accepts a verified server")
{
    trust_test_authority();

    connect("localhost");
    REQUIRE_EQ(next_event(), "connected");

    client.ws_send("hello");
    CHECK_EQ(next_event(), "abc:hello");

    client.ws_close();
    CHECK_EQ(next_event(), "disconnected");
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketSslFixture, "Secure websocket client refuses a server which is not verified")
{
    SUBCASE("Unknown authority") {
        connect("localhost");
    }

    SUBCASE("Certificate of another host") {
        trust_test_authority();
        connect("127.0.0.1");
    }

    CHECK_EQ(next_event(), "ssl handshake");
}

// --------------------------------------------------------------------------
// A TLS session cannot be used again: each connection needs a new one
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketSslFixture, "Secure websocket client can connect again after an error")
{
    connect("localhost");
    REQUIRE_EQ(next_event(), "ssl handshake");

    trust_test_authority();
    client.ws_connect();
    REQUIRE_EQ(next_event(), "connected");

    client.ws_send("hello");
    CHECK_EQ(next_event(), "abc:hello");
}

// --------------------------------------------------------------------------
// The server name (SNI) is never an IP address, see RFC 6066, 3
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketSslFixture, "Server name sent by the clients")
{
    // Called by the server for each connection, before the end of the handshake
    int (*add_server_name)(SSL*, int*, void*) = [](SSL* ssl, int*, void* fixture) {
        const char* name = SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name);
        static_cast<WebsocketSslFixture*>(fixture)->add_event(name ? name : "no server name");

        return SSL_TLSEXT_ERR_OK;
    };
    auto* server_context = server_app.ssl_context().native_handle();
    SSL_CTX_set_tlsext_servername_callback(server_context, add_server_name);
    SSL_CTX_set_tlsext_servername_arg(server_context, this);
    client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none);

    std::string host;
    std::string expected_name;

    SUBCASE("Host name") {
        host = "localhost";
        expected_name = "localhost";
    }

    SUBCASE("IP address") {
        host = "127.0.0.1";
        expected_name = "no server name";
    }

    CHECK_FALSE(client.get("https://" + host + ":" + std::to_string(server.port()) + "/").first);
    CHECK_EQ(next_event(), expected_name);

    connect(host);
    CHECK_EQ(next_event(), expected_name);
    CHECK_EQ(next_event(), "connected");
}

// --------------------------------------------------------------------------
// The server sends its response, but never answers to the end of the TLS session
// --------------------------------------------------------------------------
TEST_CASE("HTTPS client does not wait for the server to end the TLS session")
{
    constexpr auto timeout = std::chrono::seconds(3);

    const auto certificates = make_localhost_certificates();
    asio::ssl::context server_context(asio::ssl::context::tls_server);
    server_context.use_certificate_chain(asio::buffer(certificates.certificat_chain));
    server_context.use_private_key(asio::buffer(certificates.private_key), asio::ssl::context::pem);

    asio::io_context server_ioc;
    asio::ip::tcp::acceptor acceptor(server_ioc, {asio::ip::make_address("127.0.0.1"), 0});
    const std::string url = "https://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()) + "/";
    std::string header = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n";
    std::promise<void> test_ended;

    beauty::application app;
    app.client_ssl_context().set_verify_mode(asio::ssl::verify_none); // Self-signed certificate
    std::function<void()> use_client;

    SUBCASE("Synchronous") {
        use_client = [&] { CHECK_FALSE(beauty::client(app).get(url).first); };
    }

    SUBCASE("Asynchronous") {
        SUBCASE("Connection kept open") {}
        SUBCASE("Connection: close") { header += "Connection: close\r\n"; }

        use_client = [&] {
            std::promise<bool> succeeded;
            beauty::client client(app);
            client.get(url, [&](boost::system::error_code ec, beauty::response&&) {
                succeeded.set_value(!ec);
            });
            CHECK(succeeded.get_future().get());
        };
    }

    std::thread server([&] {
        boost::system::error_code ec;
        asio::ssl::stream<asio::ip::tcp::socket> stream(server_ioc, server_context);
        acceptor.accept(stream.next_layer(), ec);
        stream.handshake(asio::ssl::stream_base::server, ec);

        beast::flat_buffer buffer;
        beast::http::request<beast::http::empty_body> request;
        beast::http::read(stream, buffer, request, ec);
        asio::write(stream, asio::buffer(header + "\r\n"), ec);

        test_ended.get_future().wait();
    });

    auto client_ended = std::async(std::launch::async, [&] {
        use_client();
        app.stop();
    });
    CHECK(client_ended.wait_for(timeout) == std::future_status::ready);

    // Closes the connection, even if the client is still waiting
    test_ended.set_value();
    server.join();
}

#if defined(_WIN32)
// --------------------------------------------------------------------------
// OpenSSL does not use the Windows certificates by itself
// --------------------------------------------------------------------------
TEST_CASE("HTTPS client trusts the authorities of Windows")
{
    beauty::application app;
    auto* store = SSL_CTX_get_cert_store(app.client_ssl_context().native_handle());

    CHECK_GT(sk_X509_OBJECT_num(X509_STORE_get0_objects(store)), 0);
}
#elif defined(__linux__)
// --------------------------------------------------------------------------
// OpenSSL may be built with another default directory than the system one
// --------------------------------------------------------------------------
static bool is_trusted(X509_STORE* store, X509* certificate)
{
    X509_STORE_CTX* verification = X509_STORE_CTX_new();
    X509_STORE_CTX_init(verification, store, certificate, nullptr);
    X509_STORE_CTX_set_flags(verification, X509_V_FLAG_NO_CHECK_TIME);
    const bool is_verified = X509_verify_cert(verification) == 1;
    X509_STORE_CTX_free(verification);

    return is_verified;
}

// --------------------------------------------------------------------------
TEST_CASE("HTTPS client trusts the authorities of Linux")
{
    // Debian, Ubuntu, Alpine...
    BIO* system_file = BIO_new_file("/etc/ssl/certs/ca-certificates.crt", "r");
    if (!system_file) {
        MESSAGE("No system authorities, nothing to check");
        return;
    }
    X509* authority = PEM_read_bio_X509(system_file, nullptr, nullptr, nullptr);
    BIO_free(system_file);
    REQUIRE(authority);

    beauty::application app;
    X509_STORE* client_store = SSL_CTX_get_cert_store(app.client_ssl_context().native_handle());
    CHECK(is_trusted(client_store, authority));

    // Not accepted without the authorities of the system
    X509_STORE* empty_store = X509_STORE_new();
    CHECK_FALSE(is_trusted(empty_store, authority));

    X509_STORE_free(empty_store);
    X509_free(authority);
}
#endif

#endif
