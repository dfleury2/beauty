#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <chrono>
#include <future>
#include <string>

// --------------------------------------------------------------------------
// The same client can be used for HTTP requests and for WebSocket connections
// --------------------------------------------------------------------------
TEST_CASE("Websocket client - connection from an already used client")
{
    using namespace std::chrono_literals;

    constexpr auto timeout = 2s;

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
