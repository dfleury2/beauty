#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <thread>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;

// --------------------------------------------------------------------------
struct MaxConnectionsFixture
{
    using websocket = beast::websocket::stream<asio::ip::tcp::socket>;

    MaxConnectionsFixture()
    {
        server.add_route("/").get([](const beauty::request&, beauty::response&) {});
        server.add_route("/ws").ws(beauty::ws_handler{});
    }

    void listen()
    {
        server.listen(0, "127.0.0.1");
        endpoint = {asio::ip::make_address("127.0.0.1"),
            static_cast<asio::ip::port_type>(server.endpoint().port())};
    }

    // False if the server closed the connection, which stays open otherwise
    static bool get(asio::ip::tcp::socket& client)
    {
        beast::http::request<beast::http::empty_body> request{beast::http::verb::get, "/", 11};
        request.set(beast::http::field::host, "127.0.0.1");
        boost::system::error_code ec;
        beast::http::write(client, request, ec);

        beast::flat_buffer buffer;
        beast::http::response<beast::http::string_body> response;
        beast::http::read(client, buffer, response, ec);

        return !ec;
    }

    // The server needs some time to see that a client is disconnected
    bool is_accepted_again()
    {
        constexpr auto timeout = std::chrono::seconds(2);
        constexpr auto poll_period = std::chrono::milliseconds(10);

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            asio::ip::tcp::socket client(client_ioc);
            client.connect(endpoint);
            if (get(client)) {
                return true;
            }
            std::this_thread::sleep_for(poll_period);
        }

        return false;
    }

    static constexpr std::size_t max_connections = 2;

    beauty::application app;
    beauty::server server{app};
    asio::ip::tcp::endpoint endpoint;
    asio::io_context client_ioc;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(MaxConnectionsFixture, "Too many connections are refused")
{
    server.max_connections(max_connections);
    listen();

    asio::ip::tcp::socket http_client(client_ioc);
    http_client.connect(endpoint);
    REQUIRE(get(http_client));

    // A WebSocket is only one connection, even if it starts with an HTTP request
    websocket ws_client(client_ioc);
    ws_client.next_layer().connect(endpoint);
    ws_client.handshake("127.0.0.1", "/ws");

    asio::ip::tcp::socket refused_client(client_ioc);
    refused_client.connect(endpoint);
    CHECK_FALSE(get(refused_client));

    // The open connections still work
    CHECK(get(http_client));

    SUBCASE("HTTP connection closed") {
        http_client.close();
        CHECK(is_accepted_again());
    }

    SUBCASE("WebSocket closed") {
        ws_client.close(beast::websocket::close_code::normal);
        CHECK(is_accepted_again());
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(MaxConnectionsFixture, "The number of connections is not limited by default")
{
    constexpr std::size_t connection_count = 50;
    listen();

    std::vector<asio::ip::tcp::socket> clients;
    for (std::size_t index = 0; index < connection_count; ++index) {
        clients.emplace_back(client_ioc).connect(endpoint);
        CHECK(get(clients.back()));
    }
}

// --------------------------------------------------------------------------
// There is one acceptor for IPv4, and another one for IPv6
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(MaxConnectionsFixture, "Connections accepted at the same time on two addresses")
{
    constexpr int round_count = 200;
    constexpr int worker_count = 2;
    constexpr auto accept_duration = std::chrono::milliseconds(5);

    // Not available on every computer
    boost::system::error_code ec;
    asio::ip::tcp::acceptor ipv6_acceptor(client_ioc);
    ipv6_acceptor.open(asio::ip::tcp::v6(), ec);
    if (!ec) {
        ipv6_acceptor.bind({asio::ip::make_address("::1"), 0}, ec);
    }
    if (ec) {
        MESSAGE("IPv6 is not available: ", ec.message());
        return;
    }

    server.max_connections(1);
    server.concurrency(worker_count);
    server.listen(0, "");
    REQUIRE_EQ(server.endpoints().size(), 2);

    std::size_t most_connections = 0;
    for (int round = 0; round < round_count; ++round) {
        // Keep the workers busy until both connections are waiting
        std::atomic<int> busy_workers{0};
        std::atomic<bool> connected{false};
        for (int worker = 0; worker < worker_count; ++worker) {
            app.post([&busy_workers, &connected] {
                ++busy_workers;
                while (!connected) {
                }
                --busy_workers;
            });
        }
        while (busy_workers < worker_count) {
            std::this_thread::yield();
        }

        std::vector<asio::ip::tcp::socket> clients;
        for (const auto& server_endpoint : server.endpoints()) {
            const auto* address = server_endpoint.address().is_v6() ? "::1" : "127.0.0.1";
            clients.emplace_back(client_ioc).connect(
                {asio::ip::make_address(address), server_endpoint.port()});
        }

        // Both are accepted now, by two workers
        connected = true;
        while (busy_workers > 0) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(accept_duration);
        most_connections = std::max(most_connections, server.router().connections().size());

        // Wait for the end of these connections before the next ones
        clients.clear();
        while (server.router().connections().size() > 0) {
            std::this_thread::yield();
        }
    }

    CHECK_EQ(most_connections, 1);
}
