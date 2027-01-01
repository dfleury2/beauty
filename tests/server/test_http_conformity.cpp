#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <atomic>
#include <string>

#include "raw_request.hpp"

using beauty::test::get_raw_response;
using beauty::test::send_raw_request;

// --------------------------------------------------------------------------
struct HttpConformityFixture
{
    HttpConformityFixture()
    {
        server.add_route("/").get([this](const beauty::request&, beauty::response& response) {
            ++call_count;
            response.body() = "root";
        });
        server.add_route("/person/:id").get([](const beauty::request& request, beauty::response& response) {
            response.body() = "id=" + request.a("id").as_string() + " name=" + request.a("name").as_string()
                + " host=" + std::string(request[beauty::http::field::host]);
        });
        server.add_route("/upload").post([this](const beauty::request&, beauty::response&) { ++call_count; });
        server.add_route("/dated").get([](const beauty::request&, beauty::response& response) {
            response.set(beauty::http::field::date, "Sun, 06 Nov 1994 08:49:37 GMT");
        });
        server.listen(0, "127.0.0.1");
    }

    std::string send(const std::string& request) { return send_raw_request(server.port(), request); }

    std::atomic_int call_count = 0;
    beauty::application app;
    beauty::server server{app};
};

// --------------------------------------------------------------------------
static bool
starts_with(const std::string& text, const std::string& start)
{
    return text.rfind(start, 0) == 0;
}

// --------------------------------------------------------------------------
static std::string
get_body(const std::string& response)
{
    const std::string separator = "\r\n\r\n";
    const auto position = response.find(separator);

    return position == std::string::npos ? std::string() : response.substr(position + separator.size());
}

// --------------------------------------------------------------------------
// See RFC 9112, 3.2
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(HttpConformityFixture, "Exactly one Host header is required by HTTP/1.1")
{
    SUBCASE("Without Host") {
        CHECK(starts_with(send("GET / HTTP/1.1\r\nConnection: close\r\n\r\n"), "HTTP/1.1 400 "));
        CHECK_EQ(call_count, 0);
    }

    SUBCASE("Two Host") {
        const auto response = send("GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\nConnection: close\r\n\r\n");
        CHECK(starts_with(response, "HTTP/1.1 400 "));
        CHECK_EQ(call_count, 0);
    }

    SUBCASE("Empty Host") {
        CHECK(starts_with(send("GET / HTTP/1.1\r\nHost:\r\nConnection: close\r\n\r\n"), "HTTP/1.1 200 "));
    }

    SUBCASE("Without Host in HTTP/1.0") {
        CHECK(starts_with(send("GET / HTTP/1.0\r\n\r\n"), "HTTP/1.0 200 "));
    }
}

// --------------------------------------------------------------------------
// See RFC 9112, 3.2.2: the host of the target replaces the Host header
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(HttpConformityFixture, "The target of a request may be a full url")
{
    const auto get = [this](const std::string& target) {
        return send("GET " + target + " HTTP/1.1\r\nHost: other\r\nConnection: close\r\n\r\n");
    };

    CHECK_EQ(get_body(get("http://beauty:8085/person/1?name=me")), "id=1 name=me host=beauty:8085");
    CHECK_EQ(get_body(get("http://beauty")), "root");

    // A url in the query is not the target
    CHECK_EQ(get_body(get("/person/1?name=http://beauty/")), "id=1 name=http://beauty/ host=other");

    CHECK(starts_with(get("http://beauty:port/"), "HTTP/1.1 400 "));
}

// --------------------------------------------------------------------------
// See RFC 9112, 2.2
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(HttpConformityFixture, "A malformed request receives a response")
{
    std::string request;
    SUBCASE("Request line") { request = "hello\r\n\r\n"; }
    SUBCASE("Header") { request = "GET / HTTP/1.1\r\nHost: a\r\nno separator\r\n\r\n"; }
    SUBCASE("Content-Length") { request = "POST /upload HTTP/1.1\r\nHost: a\r\nContent-Length: a\r\n\r\n"; }
    SUBCASE("Chunk of a body") {
        request = "POST /upload HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\nno size\r\n";
    }

    const auto response = send(request);

    INFO("Response: ", response);
    CHECK(starts_with(response, "HTTP/1.1 400 "));
    CHECK_NE(response.find("\r\nConnection: close\r\n"), std::string::npos);
    CHECK_EQ(call_count, 0);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(HttpConformityFixture, "No body in the response to a refused HEAD request")
{
    const auto response = send("HEAD / HTTP/1.1\r\n\r\n");

    INFO("Response: ", response);
    CHECK(starts_with(response, "HTTP/1.1 400 "));
    CHECK_EQ(get_body(response), "");
}

// --------------------------------------------------------------------------
// See RFC 9110, 6.6.1
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(HttpConformityFixture, "The responses have a date")
{
    CHECK_NE(get_raw_response(server.port(), "/").find("\r\nDate: "), std::string::npos);
    CHECK_NE(get_raw_response(server.port(), "/unknown").find("\r\nDate: "), std::string::npos);

    // The one of the route is kept
    const auto response = get_raw_response(server.port(), "/dated");
    CHECK_NE(response.find("\r\nDate: Sun, 06 Nov 1994 08:49:37 GMT\r\n"), std::string::npos);
}
