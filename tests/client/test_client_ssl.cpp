#include <doctest/doctest.h>

#if BEAUTY_ENABLE_OPENSSL

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <boost/asio/ssl.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <iterator>
#include <string>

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
#endif

#endif
