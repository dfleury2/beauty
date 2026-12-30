#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <thread>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace {
constexpr auto server_timeout = std::chrono::milliseconds(300);
constexpr auto short_pause = std::chrono::milliseconds(60);
constexpr int pause_count = 10; // Together, longer than the server timeout
constexpr std::size_t large_body_size = 32 * 1024 * 1024;
}

// --------------------------------------------------------------------------
// A raw client, connected to a server with a short timeout
// --------------------------------------------------------------------------
struct TimeoutFixture
{
    TimeoutFixture()
    {
        server.timeout(server_timeout);
        server.add_route("/").get([](const beauty::request&, beauty::response& response) {
            response.body() = "alive";
        });
        server.add_route("/large").get([](const beauty::request&, beauty::response& response) {
            response.body() = std::string(large_body_size, '!');
        });
        server.add_route("/upload").post([this](const beauty::request& request, beauty::response&) {
            uploaded_size = request.body().size();
        });
    }

    void connect()
    {
        constexpr int receive_buffer_size = 64 * 1024;

        server.listen(0, "127.0.0.1");
        client.open(asio::ip::tcp::v4());
        client.set_option(asio::socket_base::receive_buffer_size(receive_buffer_size));
        client.connect(asio::ip::tcp::endpoint(
            asio::ip::make_address("127.0.0.1"), server.endpoint().port()));
    }

    // Write errors are ignored: the server may have closed the connection
    void send(const std::string& text)
    {
        boost::system::error_code ec;
        asio::write(client, asio::buffer(text), ec);
    }

    // Read until the server closes the connection
    bool is_closed_by_server()
    {
        constexpr auto max_duration = std::chrono::seconds(3);

        bool is_closed = false;
        asio::async_read(client, asio::dynamic_buffer(received),
            [&is_closed](boost::system::error_code ec, std::size_t) {
                is_closed = (ec != asio::error::operation_aborted);
            });
        client_ioc.restart();
        client_ioc.run_for(max_duration);

        // Never leave a pending read on the local variables
        boost::system::error_code ec;
        client.cancel(ec);
        client_ioc.restart();
        client_ioc.run();

        return is_closed;
    }

    std::atomic<std::size_t> uploaded_size = 0;
    beauty::application app;
    beauty::server server{app};

    asio::io_context client_ioc;
    asio::ip::tcp::socket client{client_ioc};
    std::string received;
};

// --------------------------------------------------------------------------
// A client must not keep a connection for ever without using it
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TimeoutFixture, "Inactive connections are closed")
{
    connect();

    SUBCASE("Nothing is sent") {
        CHECK(is_closed_by_server());
    }

    SUBCASE("Incomplete header") {
        send("GET / HTTP/1.1\r\nHost: ");
        CHECK(is_closed_by_server());
    }

    SUBCASE("Incomplete body") {
        send("POST /upload HTTP/1.1\r\nHost: beauty\r\nContent-Length: 10\r\n\r\n12345");
        CHECK(is_closed_by_server());
        CHECK_EQ(uploaded_size, 0);
    }

    SUBCASE("Nothing more after a response") {
        send("GET / HTTP/1.1\r\nHost: beauty\r\n\r\n");
        CHECK(is_closed_by_server());
        CHECK_NE(received.find("alive"), std::string::npos);
    }

    SUBCASE("The response is not read") {
        send("GET /large HTTP/1.1\r\nHost: beauty\r\n\r\n");
        std::this_thread::sleep_for(3 * server_timeout);
        CHECK(is_closed_by_server());
        CHECK_LT(received.size(), large_body_size);
    }
}

// --------------------------------------------------------------------------
// Slowloris: the header is sent slowly, but never stops
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TimeoutFixture, "The whole header must be received before the timeout")
{
    connect();

    send("GET / HTTP/1.1\r\n");
    for (int header = 0; header < pause_count; ++header) {
        std::this_thread::sleep_for(short_pause);
        send("X-Header-" + std::to_string(header) + ": slow\r\n");
    }
    send("\r\n");

    CHECK(is_closed_by_server());
    CHECK(received.empty());
}

// --------------------------------------------------------------------------
// The timeout is not a limit on the duration of the transfers
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TimeoutFixture, "Slow transfers are not interrupted")
{
    SUBCASE("Request body") {
        connect();
        send("POST /upload HTTP/1.1\r\nHost: beauty\r\n"
            "Content-Length: " + std::to_string(pause_count) + "\r\n\r\n");
        for (int byte = 0; byte < pause_count; ++byte) {
            std::this_thread::sleep_for(short_pause);
            send("!");
        }

        CHECK(is_closed_by_server());
        CHECK_EQ(uploaded_size, pause_count);
    }

    SUBCASE("Response body") {
        connect();
        send("GET /large HTTP/1.1\r\nHost: beauty\r\nConnection: close\r\n\r\n");

        std::string part(large_body_size / pause_count, '\0');
        std::size_t received_size = 0;
        boost::system::error_code ec;
        while (!ec) {
            std::this_thread::sleep_for(short_pause);
            received_size += asio::read(client, asio::buffer(part), ec);
        }

        CHECK_GT(received_size, large_body_size); // With the header
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TimeoutFixture, "Route timeout replaces the server one")
{
    beauty::server_route_info info;
    const auto on_upload = [this](const beauty::request& request, beauty::response& response) {
        uploaded_size = request.body().size();
        response.body() = "uploaded";
    };
    const std::string incomplete_upload =
        "POST /route HTTP/1.1\r\nHost: beauty\r\nContent-Length: 10\r\n\r\n12345";

    SUBCASE("Longer, for the request body") {
        info.timeout = 4 * server_timeout;
        server.add_route("/route").post(info, on_upload);
        connect();

        send(incomplete_upload);
        std::this_thread::sleep_for(2 * server_timeout);
        send("67890");
        CHECK(is_closed_by_server());
        CHECK_EQ(uploaded_size, 10);
    }

    SUBCASE("Longer, for the response body") {
        info.timeout = 4 * server_timeout;
        server.add_route("/route").get(info, [](const beauty::request&, beauty::response& response) {
            response.body() = std::string(large_body_size, '!');
        });
        connect();

        send("GET /route HTTP/1.1\r\nHost: beauty\r\n\r\n");
        std::this_thread::sleep_for(2 * server_timeout);
        CHECK(is_closed_by_server());
        CHECK_GT(received.size(), large_body_size); // With the header
    }

    SUBCASE("Shorter") {
        server.timeout(std::chrono::minutes(1));
        info.timeout = server_timeout;
        server.add_route("/route").post(info, on_upload);
        connect();

        send(incomplete_upload);
        CHECK(is_closed_by_server());
        CHECK_EQ(uploaded_size, 0);
    }

    SUBCASE("Shorter, but not for the next request") {
        server.timeout(std::chrono::minutes(1));
        info.timeout = server_timeout;
        server.add_route("/route").post(info, on_upload);
        connect();

        send(incomplete_upload + "67890");
        std::this_thread::sleep_for(2 * server_timeout);
        send("GET / HTTP/1.1\r\nHost: beauty\r\nConnection: close\r\n\r\n");
        CHECK(is_closed_by_server());
        CHECK_NE(received.find("uploaded"), std::string::npos);
        CHECK_NE(received.find("alive"), std::string::npos);
    }
}

// --------------------------------------------------------------------------
// The time taken by the application is not the fault of the client
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TimeoutFixture, "A postponed response may be longer than the timeout")
{
    asio::steady_timer timer(app.ioc());
    server.add_route("/postponed").get([&timer](const beauty::request&, beauty::response& response) {
        response.postpone();
        timer.expires_after(2 * server_timeout);
        timer.async_wait([&response](auto) {
            response.body() = "postponed";
            response.done();
        });
    });
    connect();

    send("GET /postponed HTTP/1.1\r\nHost: beauty\r\n\r\n");
    CHECK(is_closed_by_server());
    CHECK_NE(received.find("postponed"), std::string::npos);
}

// --------------------------------------------------------------------------
// WebSocket connections have their own timeouts
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TimeoutFixture, "An inactive WebSocket stays open")
{
    beauty::ws_handler handler;
    handler.on_receive = [](const beauty::ws_context& context, const char* data, std::size_t size, bool) {
        if (auto session = context.ws_session.lock()) {
            session->send(std::string(data, size));
        }
    };
    server.add_route("/ws").ws(std::move(handler));
    connect();

    beast::websocket::stream<asio::ip::tcp::socket&> websocket(client);
    websocket.handshake("beauty", "/ws");
    std::this_thread::sleep_for(2 * server_timeout);

    boost::system::error_code ec;
    beast::flat_buffer echo;
    websocket.write(asio::buffer(std::string("hello")), ec);
    websocket.read(echo, ec);
    CHECK_FALSE(ec);
    CHECK_EQ(beast::buffers_to_string(echo.data()), "hello");
}
