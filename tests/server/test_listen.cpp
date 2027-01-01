#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <stdexcept>
#include <string>

#include "raw_request.hpp"

using beauty::test::get_raw_response;

// --------------------------------------------------------------------------
TEST_CASE("Server listening on two ports")
{
    beauty::application app;
    beauty::server server(app);
    server.add_route("/").get([](const beauty::request&, beauty::response&) {});

    server.listen(0, "127.0.0.1");
    server.listen(0, "127.0.0.1");

    // A failure to listen stops the application
    REQUIRE_FALSE(app.is_stopped());
    REQUIRE_EQ(server.endpoints().size(), 2);
    for (const auto& endpoint : server.endpoints()) {
        CHECK_EQ(get_raw_response(endpoint.port(), "/").rfind("HTTP/1.1 200 ", 0), 0);
    }
}

// --------------------------------------------------------------------------
// Otherwise, the connections would go to any of the servers
// --------------------------------------------------------------------------
TEST_CASE("Two servers cannot listen on the same port")
{
    beauty::application first_app;
    beauty::server first_server(first_app);
    first_server.listen(0, "127.0.0.1");

    beauty::application second_app;
    beauty::server second_server(second_app);
    second_server.listen(first_server.port(), "127.0.0.1");

    CHECK(second_app.is_stopped());
    CHECK_FALSE(first_app.is_stopped());
}

// --------------------------------------------------------------------------
// The open connections use the routes: adding one would move them
// --------------------------------------------------------------------------
TEST_CASE("Routes cannot be added once the server is listening")
{
    const auto callback = [](const beauty::request&, beauty::response&) {};

    beauty::application app;
    beauty::server server(app);
    server.add_route("/").get(callback);
    server.listen(0, "127.0.0.1");

    SUBCASE("HTTP route") { CHECK_THROWS_AS(server.add_route("/late").get(callback), std::logic_error); }
    SUBCASE("HTTP route with its settings") {
        CHECK_THROWS_AS(server.add_route("/late").get(beauty::server_route_info{}, callback), std::logic_error);
    }
    SUBCASE("WebSocket route") { CHECK_THROWS_AS(server.add_route("/late").ws({}), std::logic_error); }
    SUBCASE("Swagger") { CHECK_THROWS_AS(server.enable_swagger("/late"), std::logic_error); }

    // The server still works, without the refused route
    CHECK_EQ(get_raw_response(server.port(), "/").rfind("HTTP/1.1 200 ", 0), 0);
    CHECK_EQ(get_raw_response(server.port(), "/late").rfind("HTTP/1.1 404 ", 0), 0);

    // The connections may go on if the application is started again
    server.stop();
    CHECK_THROWS_AS(server.add_route("/late").get(callback), std::logic_error);
}

// --------------------------------------------------------------------------
// On Linux, 70000 would be the port 4464
// --------------------------------------------------------------------------
TEST_CASE("Server does not listen on an invalid port")
{
    beauty::application app;
    beauty::server server(app);

    for (const int port : {-1, 65536, 70000}) {
        INFO("Port ", port);
        CHECK_THROWS_AS(server.listen(port, "127.0.0.1"), std::out_of_range);
        CHECK(server.endpoints().empty());
    }

    // Nothing has been started: a valid port can still be used
    CHECK_FALSE(app.is_started());
    server.add_route("/").get([](const beauty::request&, beauty::response&) {});
    server.listen(0, "127.0.0.1");
    CHECK_EQ(get_raw_response(server.port(), "/").rfind("HTTP/1.1 200 ", 0), 0);
}
