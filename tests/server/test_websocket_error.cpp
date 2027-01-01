#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace {
constexpr auto timeout = std::chrono::seconds(5);
}

// --------------------------------------------------------------------------
// Server with a connected WebSocket client, counting the calls to on_error
// --------------------------------------------------------------------------
struct WebsocketErrorFixture
{
    WebsocketErrorFixture()
    {
        beauty::ws_handler handler;
        handler.on_connect = [this](const beauty::ws_context& context) {
            session = context.ws_session;
            session_connected.set_value();
        };
        handler.on_error = [this](boost::system::error_code, const char*) { ++error_count; };
        handler.on_disconnect = [this](const beauty::ws_context&) {
            session_disconnected.set_value();
            if (throws_on_disconnect) {
                throw std::runtime_error("on_disconnect error");
            }
        };
        server->add_route("/ws").ws(std::move(handler));
        server->listen(0, "127.0.0.1");

        client.next_layer().connect(asio::ip::tcp::endpoint(
            asio::ip::make_address("127.0.0.1"), server->endpoint().port()));
        client.handshake("127.0.0.1", "/ws");
        REQUIRE(session_connected.get_future().wait_for(timeout) == std::future_status::ready);
    }

    std::weak_ptr<beauty::websocket_session> session;
    std::promise<void> session_connected;
    std::promise<void> session_disconnected;
    std::atomic<int> error_count{0};
    std::atomic<bool> throws_on_disconnect{false};

    beauty::application app;
    std::unique_ptr<beauty::server> server = std::make_unique<beauty::server>(app);

    asio::io_context client_ioc;
    beast::websocket::stream<asio::ip::tcp::socket> client{client_ioc};
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketErrorFixture, "WebSocket server handler is notified of a lost connection")
{
    // Without the WebSocket closing handshake
    client.next_layer().close();

    REQUIRE(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
    CHECK_EQ(error_count.load(), 1);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketErrorFixture, "WebSocket server handler is not notified of a normal close")
{
    client.close(beast::websocket::close_code::normal);

    REQUIRE(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
    CHECK_EQ(error_count.load(), 0);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketErrorFixture, "WebSocket closed by the server after the waiting messages")
{
    if (const auto opened_session = session.lock()) {
        opened_session->send("first");
        opened_session->send("last");
        opened_session->close();
        opened_session->close(); // Nothing more to do
        opened_session->send("too late");
    }

    // Until the end of the connection
    std::vector<std::string> messages;
    boost::system::error_code ec;
    while (!ec) {
        beast::flat_buffer buffer;
        client.read(buffer, ec);
        if (!ec) {
            messages.push_back(beast::buffers_to_string(buffer.data()));
        }
    }

    CHECK_EQ(ec, beast::websocket::error::closed);
    CHECK(messages == std::vector<std::string>{"first", "last"});
    REQUIRE(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
    CHECK_EQ(error_count.load(), 0);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketErrorFixture, "WebSocket server handler is not used after its server")
{
    constexpr auto aborted_read_duration = std::chrono::milliseconds(100);

    // The read of the session is aborted afterwards, once the application is started again
    server.reset();
    app.start();
    std::this_thread::sleep_for(aborted_read_duration);

    CHECK(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
    CHECK_EQ(error_count.load(), 0);
}

// --------------------------------------------------------------------------
// The session calls on_disconnect from its destructor, or from the one of the server: an
// exception leaving them stops the program
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketErrorFixture, "Exception in on_disconnect does not stop the program")
{
    throws_on_disconnect = true;

    SUBCASE("Connection closed by the client") {
        client.close(beast::websocket::close_code::normal);
        CHECK(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);

        // Wait for the end of the session
        server.reset();
    }

    SUBCASE("Connection still open when the server is destroyed") {
        server.reset();
        CHECK(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
    }
}
