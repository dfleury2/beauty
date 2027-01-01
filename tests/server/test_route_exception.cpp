#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/exception.hpp>
#include <beauty/server.hpp>

#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

// --------------------------------------------------------------------------
struct RouteExceptionFixture
{
    beauty::response get(const std::string& path)
    {
        constexpr auto timeout = std::chrono::seconds(5);

        server.listen(0, "127.0.0.1");
        const auto url = "http://127.0.0.1:" + std::to_string(server.port()) + path;

        // Read the errors reported by the server
        std::ostringstream captured_errors;
        auto* previous_buffer = std::cerr.rdbuf(captured_errors.rdbuf());
        auto [ec, response] = beauty::client(client_app).get_before(timeout, url);
        std::cerr.rdbuf(previous_buffer);
        errors = captured_errors.str();

        CHECK_FALSE(ec);

        return response;
    }

    std::string errors;
    beauty::application server_app;
    beauty::server server{server_app};
    beauty::application client_app;
};

// --------------------------------------------------------------------------
// Convenient for an internal server, but the message may contain a path, a SQL
// request, a password... which must be hidden by a public one
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(RouteExceptionFixture, "Internal exception message")
{
    const std::string message = "Unable to open /etc/beauty/database.conf";
    server.add_route("/users/:id").get([message](const beauty::request&, beauty::response&) {
        throw std::runtime_error(message);
    });

    beauty::response response;
    SUBCASE("Sent to the client by default") {
        response = get("/users/1?token=1234");
        CHECK_NE(response.body().find(message), std::string::npos);
    }

    SUBCASE("Hidden when the exceptions are not exposed") {
        server.expose_exceptions(false);
        response = get("/users/1?token=1234");
        CHECK_EQ(response.body().find(message), std::string::npos);
    }

    CHECK_EQ(response.result(), beauty::http::status::internal_server_error);

    // Always reported by the server, without the values sent by the client
    CHECK_NE(errors.find("GET /users/:id: " + message), std::string::npos);
    CHECK_EQ(errors.find("token"), std::string::npos);
}

// --------------------------------------------------------------------------
// The message of a beauty exception is chosen for the client
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(RouteExceptionFixture, "A beauty exception message is always sent to the client")
{
    server.expose_exceptions(false);
    server.add_route("/").get([](const beauty::request&, beauty::response&) {
        throw beauty::http_error::client::bad_request("The name is missing");
    });

    const auto response = get("/");

    CHECK_EQ(response.result(), beauty::http::status::bad_request);
    CHECK_EQ(response.body(), "The name is missing");
}

// --------------------------------------------------------------------------
// Any type can be thrown in C++, it must not stop the program
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(RouteExceptionFixture, "An exception of an unknown type is an internal error")
{
    server.add_route("/").get([](const beauty::request&, beauty::response&) { throw 42; });

    const auto response = get("/");

    CHECK_EQ(response.result(), beauty::http::status::internal_server_error);
    CHECK_NE(errors.find("GET /: "), std::string::npos);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(RouteExceptionFixture, "An invalid number in the request is an error of the client")
{
    server.add_route("/users/:id").get([](const beauty::request& req, beauty::response& res) {
        res.body() = std::to_string(req.a("id").as_integer());
    });

    CHECK_EQ(get("/users/abc").result(), beauty::http::status::bad_request);
}
