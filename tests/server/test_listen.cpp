#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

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
