#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// --------------------------------------------------------------------------
// The same client can be used for HTTP requests and for WebSocket connections
// --------------------------------------------------------------------------
TEST_CASE("Websocket client - connection from an already used client")
{
    using namespace std::chrono_literals;

    constexpr auto timeout = 10s;

    beauty::application server_app;
    beauty::server server(server_app);
    server.add_route("/").get([](const beauty::request&, beauty::response&) {});

    std::promise<void> first_disconnected;
    beauty::ws_handler first_route_handler;
    first_route_handler.on_disconnect = [&](const beauty::ws_context&) { first_disconnected.set_value(); };
    server.add_route("/first").ws(std::move(first_route_handler));

    std::promise<void> disconnected;
    beauty::ws_handler route_handler;
    route_handler.on_disconnect = [&](const beauty::ws_context&) { disconnected.set_value(); };
    server.add_route("/ws").ws(std::move(route_handler));
    server.listen(0, "127.0.0.1");

    const std::string address = "127.0.0.1:" + std::to_string(server.port());
    bool is_first_used = false;

    {
        beauty::application client_app;
        beauty::client client(client_app);

        SUBCASE("After an HTTP request") {
            std::promise<void> responded;
            client.get("http://" + address + "/",
                [&responded](auto, auto&&) { responded.set_value(); });
            REQUIRE(responded.get_future().wait_for(timeout) == std::future_status::ready);
        }

        // Each call opens a connection to its own URL
        SUBCASE("After another WebSocket connection") {
            std::promise<void> first_connected;
            beauty::ws_handler first_handler;
            first_handler.on_connect = [&](const beauty::ws_context&) { first_connected.set_value(); };
            client.ws("ws://" + address + "/first", std::move(first_handler));
            REQUIRE(first_connected.get_future().wait_for(timeout) == std::future_status::ready);
            is_first_used = true;
        }

        std::promise<std::string> connected;
        beauty::ws_handler handler;
        handler.on_connect = [&](const beauty::ws_context& context) {
            connected.set_value(context.route_path);
        };
        client.ws("ws://" + address + "/ws", std::move(handler));

        auto connected_path = connected.get_future();
        REQUIRE(connected_path.wait_for(timeout) == std::future_status::ready);
        CHECK_EQ(connected_path.get(), "/ws");
    }

    // The server sessions use the routes: wait for their end before destroying the server
    CHECK(disconnected.get_future().wait_for(timeout) == std::future_status::ready);
    if (is_first_used) {
        CHECK(first_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
    }
}

// --------------------------------------------------------------------------
// Reads the opening request of a WebSocket client, then closes the connection
// --------------------------------------------------------------------------
struct HandshakeServer
{
    using request = beast::http::request<beast::http::empty_body>;

    explicit HandshakeServer(const std::string& address) :
            acceptor(ioc, {asio::ip::make_address(address), 0})
    {}

    std::string port() const { return std::to_string(acceptor.local_endpoint().port()); }

    // Empty request if the client did not send it in time
    request receive(const std::string& url)
    {
        constexpr auto timeout = std::chrono::seconds(10);

        request handshake;
        beast::flat_buffer buffer;
        asio::ip::tcp::socket socket(ioc);
        acceptor.async_accept(socket, [&](boost::system::error_code accept_ec) {
            REQUIRE_FALSE(accept_ec);
            beast::http::async_read(socket, buffer, handshake,
                [](boost::system::error_code read_ec, std::size_t) { CHECK_FALSE(read_ec); });
        });

        beauty::application client_app;
        beauty::client client(client_app);
        client.ws(url, {});
        ioc.run_for(timeout);

        // Never leave a pending operation on the local variables
        if (!ioc.stopped()) {
            acceptor.close();
            socket.close();
            ioc.run();
        }

        return handshake;
    }

    asio::io_context ioc;
    asio::ip::tcp::acceptor acceptor;
};

// --------------------------------------------------------------------------
TEST_CASE("Websocket client - opening request")
{
    SUBCASE("Path and query string") {
        HandshakeServer server("127.0.0.1");
        const auto host = "127.0.0.1:" + server.port();

        const auto handshake = server.receive("ws://" + host + "/chat?token=abc&room=1");

        CHECK_EQ(std::string(handshake.target()), "/chat?token=abc&room=1");
        CHECK_EQ(std::string(handshake[beast::http::field::host]), host);
    }

    SUBCASE("Query string without path") {
        HandshakeServer server("127.0.0.1");

        const auto handshake = server.receive("ws://127.0.0.1:" + server.port() + "/?token=abc");

        CHECK_EQ(std::string(handshake.target()), "/?token=abc");
    }

    SUBCASE("IPv6 address") {
        // Not available on every computer
        std::optional<HandshakeServer> server;
        try {
            server.emplace("::1");
        }
        catch (const boost::system::system_error& ex) {
            MESSAGE("IPv6 is not available: ", ex.what());
            return;
        }
        const auto host = "[::1]:" + server->port();

        const auto handshake = server->receive("ws://" + host + "/chat");

        CHECK_EQ(std::string(handshake[beast::http::field::host]), host);
    }
}

// --------------------------------------------------------------------------
// As on the server side, the context contains the whole target
// --------------------------------------------------------------------------
TEST_CASE("Websocket client - query string received by the server")
{
    constexpr auto timeout = std::chrono::seconds(10);

    beauty::application server_app;
    beauty::server server(server_app);
    std::promise<std::string> received_token;
    std::promise<void> disconnected;
    beauty::ws_handler route_handler;
    route_handler.on_connect = [&](const beauty::ws_context& context) {
        received_token.set_value(context.attributes["token"].as_string());
    };
    route_handler.on_disconnect = [&](const beauty::ws_context&) { disconnected.set_value(); };
    server.add_route("/chat/:room").ws(std::move(route_handler));
    server.listen(0, "127.0.0.1");

    {
        beauty::application client_app;
        beauty::client client(client_app);
        std::promise<std::string> connected;
        beauty::ws_handler handler;
        handler.on_connect = [&](const beauty::ws_context& context) { connected.set_value(context.target); };
        client.ws("ws://127.0.0.1:" + std::to_string(server.port()) + "/chat/1?token=abc", std::move(handler));

        auto target = connected.get_future();
        REQUIRE(target.wait_for(timeout) == std::future_status::ready);
        CHECK_EQ(target.get(), "/chat/1?token=abc");

        auto token = received_token.get_future();
        REQUIRE(token.wait_for(timeout) == std::future_status::ready);
        CHECK_EQ(token.get(), "abc");
    }

    // The server session uses the routes: wait for its end before destroying the server
    CHECK(disconnected.get_future().wait_for(timeout) == std::future_status::ready);
}

// --------------------------------------------------------------------------
// As when the TCP connection fails: on_disconnect only follows on_connect
// --------------------------------------------------------------------------
TEST_CASE("Websocket client - connection refused by the server")
{
    constexpr auto timeout = std::chrono::seconds(10);

    // No WebSocket route
    beauty::application server_app;
    beauty::server server(server_app);
    server.listen(0, "127.0.0.1");

    std::vector<std::string> events; // Used by the client thread until the end of its application
    std::promise<void> refused;
    beauty::ws_handler handler;
    handler.on_connect = [&](const beauty::ws_context&) { events.push_back("connect"); };
    handler.on_disconnect = [&](const beauty::ws_context&) { events.push_back("disconnect"); };
    handler.on_error = [&](boost::system::error_code, const char* what) {
        events.push_back(what);
        refused.set_value();
    };

    beauty::application client_app;
    beauty::client client(client_app);
    client.ws("ws://127.0.0.1:" + std::to_string(server.port()) + "/ws", std::move(handler));
    REQUIRE(refused.get_future().wait_for(timeout) == std::future_status::ready);
    client_app.stop();

    CHECK_EQ(events.size(), 1);
    CHECK_EQ(events.front(), "handshake");
}

// --------------------------------------------------------------------------
// The connection used by ws_send() is replaced by ws() in another thread
// --------------------------------------------------------------------------
TEST_CASE("Websocket client - connections opened while another thread sends messages")
{
    constexpr int connection_count = 300;
    constexpr auto timeout = std::chrono::seconds(5);

    beauty::application server_app;
    beauty::server server(server_app);
    server.add_route("/ws").ws({});
    server.listen(0, "127.0.0.1");
    const auto url = "ws://127.0.0.1:" + std::to_string(server.port()) + "/ws";

    std::promise<void> last_connected;
    beauty::application client_app;
    beauty::client client(client_app);

    std::atomic_bool is_finished = false;
    std::thread sender([&] {
        while (!is_finished) {
            client.ws_send("message");
        }
    });
    for (int connection = 0; connection < connection_count; ++connection) {
        client.ws(url, {});
    }
    is_finished = true;
    sender.join();

    // The client still works
    beauty::ws_handler handler;
    handler.on_connect = [&last_connected](const beauty::ws_context&) { last_connected.set_value(); };
    client.ws(url, std::move(handler));
    CHECK(last_connected.get_future().wait_for(timeout) == std::future_status::ready);
}

#if !BEAUTY_ENABLE_OPENSSL
// --------------------------------------------------------------------------
// Never connected without the encryption asked by the user
// --------------------------------------------------------------------------
TEST_CASE("Websocket client - secure url without OpenSSL")
{
    std::string error;
    beauty::ws_handler handler;
    handler.on_error = [&error](boost::system::error_code, const char* what) { error = what; };

    beauty::application client_app;
    beauty::client client(client_app);
    client.ws("wss://127.0.0.1/", std::move(handler));
    client.ws_connect(); // Nothing to connect
    client_app.stop();

    CHECK_EQ(error, "OpenSSL is not activated");
}
#endif
