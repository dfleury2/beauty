#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>

#include <chrono>
#include <cstddef>
#include <string>

namespace asio = boost::asio;

// --------------------------------------------------------------------------
// The io_context is only run by hand here, there is no thread to stop
// --------------------------------------------------------------------------
struct BodyLimitFixture
{
    // Listen, send a raw request, then run the server until the client receives
    // something or its connection is closed
    std::string send(const std::string& request)
    {
        using clock = std::chrono::steady_clock;

        constexpr auto timeout = std::chrono::seconds(1);
        constexpr auto poll_period = std::chrono::milliseconds(10);

        server.listen(0, "127.0.0.1");
        client.connect(asio::ip::tcp::endpoint(
            asio::ip::make_address("127.0.0.1"), server.endpoint().port()));
        asio::write(client, asio::buffer(request));
        client.non_blocking(true);

        std::string received(1024, '\0');
        std::size_t received_size = 0;
        boost::system::error_code read_error = asio::error::would_block;
        const auto deadline = clock::now() + timeout;
        while (read_error == asio::error::would_block && clock::now() < deadline) {
            server_ioc.run_one_for(poll_period);
            received_size = client.read_some(asio::buffer(received), read_error);
        }
        received.resize(received_size);
        is_waiting = (read_error == asio::error::would_block);

        return received;
    }

    asio::io_context server_ioc;
    beauty::application app{server_ioc};
    beauty::server server{app};

    asio::io_context client_ioc;
    asio::ip::tcp::socket client{client_ioc};

    bool is_route_called = false;
    bool is_waiting = false; // Neither response nor close: the server waits for the body
    beauty::route_cb on_request = [this](const beauty::request&, beauty::response&) {
        is_route_called = true;
    };
};

// --------------------------------------------------------------------------
static std::string
make_header(const std::string& verb, std::size_t body_size)
{
    return verb + " /upload HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Content-Length: " + std::to_string(body_size) + "\r\n\r\n";
}

// --------------------------------------------------------------------------
// The body size announced by Content-Length is allocated as soon as the body
// is read: a huge one must be refused without waiting for the body, otherwise
// a few bytes sent by a client are enough to allocate 1 GiB on the server.
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BodyLimitFixture, "Request announcing a huge body is refused from its header")
{
    constexpr std::size_t announced_body_size = 1024 * 1024 * 1024;

    server.add_route("/upload").post(beauty::route_cb(on_request));
    send(make_header("POST", announced_body_size));

    CHECK_FALSE(is_waiting);
    CHECK_FALSE(is_route_called);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BodyLimitFixture, "Server body limit")
{
    constexpr std::size_t server_limit = 10;

    server.body_limit(server_limit);
    server.add_route("/upload").post(beauty::route_cb(on_request));

    SUBCASE("Body at the limit is accepted") {
        send(make_header("POST", server_limit) + std::string(server_limit, '!'));
        CHECK(is_route_called);
    }

    SUBCASE("Body over the limit is refused") {
        send(make_header("POST", server_limit + 1));
        CHECK_FALSE(is_waiting);
        CHECK_FALSE(is_route_called);
    }

    SUBCASE("Chunked body over the limit is refused") {
        send("POST /upload HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Transfer-Encoding: chunked\r\n\r\n"
            "14\r\n" + std::string(0x14, '!') + "\r\n0\r\n\r\n");
        CHECK_FALSE(is_waiting);
        CHECK_FALSE(is_route_called);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BodyLimitFixture, "Route body limit replaces the server one")
{
    constexpr std::size_t server_limit = 10;
    beauty::server_route_info info;

    server.body_limit(server_limit);

    SUBCASE("Larger limit") {
        info.body_limit = 2 * server_limit;
        server.add_route("/upload").post(info, beauty::route_cb(on_request));
        send(make_header("POST", 2 * server_limit) + std::string(2 * server_limit, '!'));
        CHECK(is_route_called);
    }

    SUBCASE("Smaller limit") {
        info.body_limit = server_limit / 2;
        server.add_route("/upload").post(info, beauty::route_cb(on_request));
        send(make_header("POST", server_limit));
        CHECK_FALSE(is_waiting);
        CHECK_FALSE(is_route_called);
    }

    SUBCASE("No route limit") {
        server.add_route("/upload").post(info, beauty::route_cb(on_request));
        send(make_header("POST", server_limit + 1));
        CHECK_FALSE(is_waiting);
        CHECK_FALSE(is_route_called);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BodyLimitFixture, "Each verb accepts its own body limit")
{
    constexpr std::size_t server_limit = 10;
    beauty::server_route_info info;
    info.body_limit = 2 * server_limit;
    info.route_info.description = "Upload";

    server.body_limit(server_limit);

    std::string verb;
    auto route = server.add_route("/upload");
    SUBCASE("GET") { verb = "GET"; route.get(info, beauty::route_cb(on_request)); }
    SUBCASE("PUT") { verb = "PUT"; route.put(info, beauty::route_cb(on_request)); }
    SUBCASE("POST") { verb = "POST"; route.post(info, beauty::route_cb(on_request)); }
    SUBCASE("PATCH") { verb = "PATCH"; route.patch(info, beauty::route_cb(on_request)); }
    SUBCASE("OPTIONS") { verb = "OPTIONS"; route.options(info, beauty::route_cb(on_request)); }
    SUBCASE("DELETE") { verb = "DELETE"; route.del(info, beauty::route_cb(on_request)); }

    // The swagger description is kept
    const auto& verb_routes = server.router().begin()->second;
    REQUIRE_EQ(verb_routes.size(), 1);
    CHECK_EQ(verb_routes.front().route_info().description, "Upload");

    send(make_header(verb, 2 * server_limit) + std::string(2 * server_limit, '!'));
    CHECK(is_route_called);
}
