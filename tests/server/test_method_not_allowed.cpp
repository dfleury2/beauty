#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <chrono>
#include <string>
#include <utility>

namespace http = beauty::http;

// --------------------------------------------------------------------------
// The path exists, but not with this method: the server tells which ones are allowed
// --------------------------------------------------------------------------
struct MethodsFixture
{
    MethodsFixture()
    {
        const auto empty_route = [](const beauty::request&, beauty::response&) {};

        server.add_route("/person/:id").get(empty_route).put(empty_route);
        server.add_route("/other").del(empty_route);
        server.listen(0, "127.0.0.1");
    }

    beauty::response send(beauty::request&& request, const std::string& path)
    {
        const auto url = "http://127.0.0.1:" + std::to_string(server.port()) + path;
        auto [ec, response] = beauty::client().send_request(std::move(request), std::chrono::seconds(2), url);
        CHECK_FALSE(ec);

        return std::move(response);
    }

    beauty::response send(http::verb method, const std::string& path)
    {
        beauty::request request;
        request.method(method);

        return send(std::move(request), path);
    }

    beauty::application app;
    beauty::server server{app};
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(MethodsFixture, "Method not allowed")
{
    SUBCASE("Method without any route") {
        const auto response = send(http::verb::post, "/person/1?name=x");
        CHECK_EQ(response.result(), http::status::method_not_allowed);
        CHECK_EQ(std::string(response[http::field::allow]), "GET, HEAD, PUT");
    }

    SUBCASE("Method used by another path") {
        const auto response = send(http::verb::delete_, "/person/1");
        CHECK_EQ(response.result(), http::status::method_not_allowed);
        CHECK_EQ(std::string(response[http::field::allow]), "GET, HEAD, PUT");
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(MethodsFixture, "Unknown path, whatever the method")
{
    CHECK_EQ(send(http::verb::get, "/unknown").result(), http::status::not_found);
    CHECK_EQ(send(http::verb::post, "/unknown").result(), http::status::not_found);
}

// --------------------------------------------------------------------------
// GET is allowed on this path, but not to open a WebSocket
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(MethodsFixture, "WebSocket on an HTTP route")
{
    beauty::request request;
    request.method(http::verb::get);
    request.set(http::field::connection, "Upgrade");
    request.set(http::field::upgrade, "websocket");

    CHECK_EQ(send(std::move(request), "/person/1").result(), http::status::not_found);
}
