#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/exception.hpp>
#include <beauty/server.hpp>

#include <chrono>
#include <cstdint>
#include <future>
#include <string>
#include <thread>

#include "raw_request.hpp"

using beauty::test::get_raw_response;
using beauty::test::send_raw_request;

// --------------------------------------------------------------------------
static bool
starts_with(const std::string& text, const std::string& start)
{
    return text.rfind(start, 0) == 0;
}

// --------------------------------------------------------------------------
struct ResponseFormatFixture
{
    ResponseFormatFixture()
    {
        server.add_route("/no_content").get([](const beauty::request&, beauty::response& response) {
            response.result(beauty::http::status::no_content);
        });
        server.add_route("/no_content_with_body").get(
            [](const beauty::request&, beauty::response& response) {
                response.result(beauty::http::status::no_content);
                response.body() = "not allowed";
            });
        server.add_route("/not_modified_exception").get(
            [](const beauty::request&, beauty::response&) {
                throw beauty::exception(beauty::http::status::not_modified, "not allowed");
            });
        server.add_route("/exception_without_code").get(
            [](const beauty::request&, beauty::response&) { throw beauty::exception("Failed"); });
        server.add_route("/exception_with_unknown_code").get(
            [](const beauty::request&, beauty::response&) {
                constexpr unsigned unknown_code = 299;
                throw beauty::exception(unknown_code, "Failed");
            });
        server.add_route("/redirect").get([](const beauty::request& request, beauty::response& response) {
            response.set_header(beauty::http::field::location, request.a("to").as_string());
        });
        server.add_route("/echo").post([](const beauty::request& request, beauty::response& response) {
            response.body() = request.body();
        });
    }

    void listen() { server.listen(0, "127.0.0.1"); }

    beauty::application app;
    beauty::server server{app};
};

// --------------------------------------------------------------------------
// Some responses must not have a body: a route setting one must not prevent the response
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ResponseFormatFixture, "Body set on a response which cannot have one")
{
    listen();

    CHECK(starts_with(get_raw_response(server.port(), "/no_content_with_body"), "HTTP/1.1 204 "));
    CHECK(starts_with(get_raw_response(server.port(), "/not_modified_exception"), "HTTP/1.1 304 "));
}

// --------------------------------------------------------------------------
// An exception leaving run() usually ends the program
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ResponseFormatFixture, "Body set on a response which cannot have one does not end run()")
{
    auto run_ended = std::async(std::launch::async, [this] { app.run(); });
    while (!app.is_started()) {
        std::this_thread::yield();
    }
    listen();

    get_raw_response(server.port(), "/no_content_with_body");
    server.stop();

    CHECK_NOTHROW(run_ended.get());
}

// --------------------------------------------------------------------------
// See RFC 9110, 8.6
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ResponseFormatFixture, "No Content-Length in a response without body")
{
    listen();

    for (const auto* path : {"/no_content", "/no_content_with_body", "/not_modified_exception"}) {
        const auto response = get_raw_response(server.port(), path);

        INFO("Response: ", response);
        CHECK(starts_with(response, "HTTP/1.1 "));
        CHECK_EQ(response.find("Content-Length"), std::string::npos);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ResponseFormatFixture, "Exception without status code is an internal error")
{
    listen();

    for (const auto* path : {"/exception_without_code", "/exception_with_unknown_code"}) {
        const auto response = get_raw_response(server.port(), path);

        INFO("Response: ", response);
        CHECK(starts_with(response, "HTTP/1.1 500 "));
    }
}

// --------------------------------------------------------------------------
// The route copies a value chosen by the client
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ResponseFormatFixture, "A header value cannot add another header")
{
    listen();

    const auto response = get_raw_response(server.port(), "/redirect?to=/%0d%0aSet-Cookie:%20id=1");

    INFO("Response: ", response);
    CHECK(starts_with(response, "HTTP/1.1 500 "));
    CHECK_EQ(response.find("\r\nSet-Cookie:"), std::string::npos);
}

// --------------------------------------------------------------------------
// The client waits for this answer before sending its body, see RFC 9110, 10.1.1
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ResponseFormatFixture, "Expect: 100-continue")
{
    constexpr auto timeout = std::chrono::milliseconds(500);
    const std::string header = " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
        "Expect: 100-continue\r\nContent-Length: 5\r\n\r\n";

    SUBCASE("The client waits before sending its body") {
        listen();
        const auto response = send_raw_request(server.port(), "POST /echo" + header, timeout);

        CHECK_EQ(response, "HTTP/1.1 100 Continue\r\n\r\n");
    }

    SUBCASE("The client sends its body without waiting") {
        listen();
        const auto response = send_raw_request(server.port(), "POST /echo" + header + "hello");

        INFO("Response: ", response);
        CHECK(starts_with(response, "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 "));
        CHECK_NE(response.find("\r\n\r\nhello"), std::string::npos);
    }

    SUBCASE("The body is refused") {
        constexpr std::uint64_t body_limit = 4;
        server.body_limit(body_limit);
        listen();
        const auto response = send_raw_request(server.port(), "POST /echo" + header);

        CHECK_EQ(response.find("100 Continue"), std::string::npos);
    }
}
