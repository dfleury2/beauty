#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <chrono>
#include <cstddef>
#include <future>
#include <string>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace {
constexpr auto timeout = std::chrono::seconds(5);

// Much more than the default limit, and than the buffers of the system
constexpr std::size_t burst_message_count = 512;
constexpr std::size_t burst_message_size = 64 * 1024;
}

// --------------------------------------------------------------------------
// Server sending a burst of messages to each client, as soon as it is connected
// --------------------------------------------------------------------------
struct WebsocketBurstFixture
{
    WebsocketBurstFixture() : server(app)
    {
        beauty::ws_handler handler;
        handler.on_connect = [](const beauty::ws_context& context) {
            const auto session = context.ws_session.lock();
            for (std::size_t index = 0; index < burst_message_count; ++index) {
                session->send(std::string(burst_message_size, 'x'));
            }
        };
        handler.on_error = [this](boost::system::error_code ec, const char*) {
            session_error.set_value(ec);
        };
        handler.on_disconnect = [this](const beauty::ws_context&) {
            session_disconnected.set_value();
        };
        server.add_route("/ws").ws(std::move(handler));
    }

    void connect_client()
    {
        server.listen(0, "127.0.0.1");

        client.next_layer().connect(asio::ip::tcp::endpoint(
            asio::ip::make_address("127.0.0.1"), server.endpoint().port()));
        client.handshake("127.0.0.1", "/ws");
    }

    std::promise<boost::system::error_code> session_error;
    std::promise<void> session_disconnected;

    beauty::application app;
    beauty::server server;

    asio::io_context client_ioc;
    beast::websocket::stream<asio::ip::tcp::socket> client{client_ioc};
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketBurstFixture, "WebSocket client which does not read is disconnected")
{
    connect_client();

    // Nothing is read: the messages are waiting on the server
    auto error = session_error.get_future();
    REQUIRE(error.wait_for(timeout) == std::future_status::ready);
    CHECK_EQ(error.get(), asio::error::no_buffer_space);
    CHECK(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketBurstFixture, "WebSocket client receives the whole burst with a higher limit")
{
    server.ws_queue_limit(burst_message_count * burst_message_size);
    connect_client();

    std::size_t received_size = 0;
    for (std::size_t index = 0; index < burst_message_count; ++index) {
        beast::flat_buffer message;
        client.read(message);
        received_size += message.size();
    }

    CHECK_EQ(received_size, burst_message_count * burst_message_size);
}

// --------------------------------------------------------------------------
TEST_CASE("WebSocket message bigger than the queue limit")
{
    static constexpr std::size_t big_message_size = 4 * 1024 * 1024;

    beauty::application app;
    beauty::server server(app);

    // The second message waits for the end of the big one
    beauty::ws_handler handler;
    handler.on_connect = [](const beauty::ws_context& context) {
        const auto session = context.ws_session.lock();
        session->send(std::string(big_message_size, 'x'));
        session->send("end");
    };
    server.add_route("/ws").ws(std::move(handler));
    server.listen(0, "127.0.0.1");

    asio::io_context client_ioc;
    beast::websocket::stream<asio::ip::tcp::socket> client(client_ioc);
    client.next_layer().connect(asio::ip::tcp::endpoint(
        asio::ip::make_address("127.0.0.1"), server.endpoint().port()));
    client.handshake("127.0.0.1", "/ws");

    beast::flat_buffer big_message;
    client.read(big_message);
    CHECK_EQ(big_message.size(), big_message_size);

    beast::flat_buffer last_message;
    client.read(last_message);
    CHECK_EQ(beast::buffers_to_string(last_message.data()), "end");
}
