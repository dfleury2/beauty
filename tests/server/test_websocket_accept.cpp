#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/exception.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <string>
#include <utility>

namespace asio = boost::asio;
namespace beast = boost::beast;

// --------------------------------------------------------------------------
// Server with a WebSocket route, which only accepts one origin
// --------------------------------------------------------------------------
struct WebsocketAcceptFixture
{
    static constexpr auto allowed_origin = "https://allowed.test";

    WebsocketAcceptFixture()
    {
        beauty::ws_handler handler;
        handler.on_connect = [this](const beauty::ws_context&) {
            ++connection_count;
            connected.set_value();
        };
        handler.on_accept = [this](const beauty::request& request) {
            room = request.a("room").as_string();

            const std::string origin(request[beast::http::field::origin]);
            if (origin.empty()) {
                throw std::runtime_error("No origin");
            }
            if (origin != allowed_origin) {
                throw beauty::http_error::client::forbidden("Origin refused");
            }
        };
        server.add_route("/chat/:room").ws(std::move(handler));
        server.listen(0, "127.0.0.1");

        socket.connect({asio::ip::make_address("127.0.0.1"),
            static_cast<asio::ip::port_type>(server.port())});
    }

    // Always on the same connection, a refused one can still be used
    beast::websocket::response_type open_websocket(const std::string& origin)
    {
        beast::websocket::stream<asio::ip::tcp::socket&> client(socket);
        client.set_option(beast::websocket::stream_base::decorator(
            [&origin](beast::websocket::request_type& request) {
                if (!origin.empty()) {
                    request.set(beast::http::field::origin, origin);
                }
            }));

        beast::websocket::response_type response;
        client.handshake(response, "127.0.0.1", "/chat/MyRoom", handshake_error);

        return response;
    }

    std::string room;
    std::atomic<int> connection_count{0};
    std::promise<void> connected;

    beauty::application app;
    beauty::server server{app};

    asio::io_context client_ioc;
    asio::ip::tcp::socket socket{client_ioc};
    boost::system::error_code handshake_error;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketAcceptFixture, "WebSocket refused by its route")
{
    beast::http::status expected_status{};
    std::string origin;
    SUBCASE("With an HTTP error") {
        origin = "https://other.test";
        expected_status = beast::http::status::forbidden;
    }
    SUBCASE("With another exception") {
        expected_status = beast::http::status::internal_server_error;
    }

    const auto refused_response = open_websocket(origin);
    CHECK_EQ(handshake_error, beast::websocket::error::upgrade_declined);
    CHECK_EQ(refused_response.result(), expected_status);
    CHECK_EQ(connection_count, 0);

    // The client may try again
    open_websocket(allowed_origin);
    CHECK_FALSE(handshake_error);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketAcceptFixture, "WebSocket accepted by its route")
{
    constexpr auto timeout = std::chrono::seconds(5);

    const auto response = open_websocket(allowed_origin);
    CHECK_FALSE(handshake_error);
    CHECK_EQ(response.result(), beast::http::status::switching_protocols);

    REQUIRE_EQ(connected.get_future().wait_for(timeout), std::future_status::ready);
    CHECK_EQ(room, "MyRoom");
}
