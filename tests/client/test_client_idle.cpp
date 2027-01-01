#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <chrono>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <string>
#include <thread>

// --------------------------------------------------------------------------
// The server closes the inactive connections: the next request needs a new one
// --------------------------------------------------------------------------
static void
check_requests_after_inactivity(beauty::application& server_app, beauty::application& client_app,
    const std::string& scheme)
{
    constexpr auto server_timeout = std::chrono::milliseconds(200);
    constexpr auto inactivity = std::chrono::milliseconds(600);
    constexpr auto request_timeout = std::chrono::seconds(5);
    constexpr int request_count = 3;

    beauty::server server(server_app);
    server.timeout(server_timeout);
    server.add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "alive";
    });
    server.listen(0, "127.0.0.1");
    const auto url = scheme + "://127.0.0.1:" + std::to_string(server.port()) + "/";

    beauty::client client(client_app);
    for (int request_index = 0; request_index < request_count; ++request_index) {
        std::promise<std::string> body;
        client.get_before(request_timeout, url,
            [&body](boost::system::error_code ec, beauty::response&& response) {
                body.set_value(ec ? "error: " + ec.message() : response.body());
            });

        INFO("Request ", request_index);
        CHECK_EQ(body.get_future().get(), "alive");

        std::this_thread::sleep_for(inactivity);
    }
    client_app.stop();
}

// --------------------------------------------------------------------------
TEST_CASE("HTTP requests after a period of inactivity")
{
    beauty::application server_app;
    beauty::application client_app;

    check_requests_after_inactivity(server_app, client_app, "http");
}

#if BEAUTY_ENABLE_OPENSSL
// --------------------------------------------------------------------------
TEST_CASE("HTTPS requests after a period of inactivity")
{
    const auto read_file = [](const std::string& name) {
        std::ifstream file(std::string(BEAUTY_CLIENT_TEST_CERTIFICATES_DIR) + "/" + name);

        return std::string{std::istreambuf_iterator<char>(file), {}};
    };
    beauty::certificates certificates;
    certificates.certificat_chain = read_file("localhost.pem");
    certificates.private_key = read_file("localhost_key.pem");

    beauty::application server_app(std::move(certificates));
    beauty::application client_app;
    client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none); // Self-signed certificate

    check_requests_after_inactivity(server_app, client_app, "https");
}
#endif
