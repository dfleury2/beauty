#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace {

constexpr auto test_timeout = std::chrono::seconds(10);

// --------------------------------------------------------------------------
// What the callbacks of the client have received
// --------------------------------------------------------------------------
class client_events
{
public:
    beauty::ws_handler make_handler()
    {
        beauty::ws_handler handler;
        handler.on_connect = [this](const beauty::ws_context&) { notify([this] { ++_connect_count; }); };
        handler.on_disconnect = [this](const beauty::ws_context&) { notify([this] { ++_disconnect_count; }); };
        handler.on_error = [this](boost::system::error_code, const char*) { notify([this] { ++_error_count; }); };
        handler.on_receive = [this](const beauty::ws_context&, const char* data, std::size_t size, bool) {
            notify([&] { _messages.emplace_back(data, size); });
        };

        return handler;
    }

    bool wait_connected(int count) { return wait([&] { return _connect_count >= count; }); }
    bool wait_disconnected() { return wait([this] { return _disconnect_count > 0; }); }
    bool wait_error() { return wait([this] { return _error_count > 0; }); }

    int error_count()
    {
        const std::lock_guard lock(_mutex);

        return _error_count;
    }

    // Empty if nothing is received
    std::string wait_message()
    {
        const bool is_received = wait([this] { return !_messages.empty(); });

        return is_received ? _messages.front() : std::string();
    }

private:
    template<class Change>
    void notify(Change&& change)
    {
        const std::lock_guard lock(_mutex);
        change();
        _changed.notify_all();
    }

    template<class Condition>
    bool wait(Condition&& condition)
    {
        std::unique_lock lock(_mutex);

        return _changed.wait_for(lock, test_timeout, condition);
    }

private:
    std::mutex _mutex;
    std::condition_variable _changed;
    int _connect_count{0};
    int _disconnect_count{0};
    int _error_count{0};
    std::vector<std::string> _messages;
};

// --------------------------------------------------------------------------
// Server handling one connection at a time, step by step
// --------------------------------------------------------------------------
class step_server
{
public:
    using websocket = beast::websocket::stream<asio::ip::tcp::socket>;

    std::string url() const
    {
        return "ws://127.0.0.1:" + std::to_string(_acceptor.local_endpoint().port()) + "/";
    }

    websocket& accept()
    {
        _websocket.emplace(_ioc);
        bool is_accepted = false;
        _acceptor.async_accept(_websocket->next_layer(), [&](boost::system::error_code ec) {
            REQUIRE_FALSE(ec);
            _websocket->async_accept([&](boost::system::error_code ec) { is_accepted = !ec; });
        });
        run();
        REQUIRE(is_accepted);

        return *_websocket;
    }

    // As when the network or the server fails
    void reset_connection()
    {
        auto& socket = _websocket->next_layer();
        socket.set_option(asio::socket_base::linger(true, 0));
        socket.close();
    }

    // Read the messages until this one, false if it never comes
    bool receive(const std::string& expected_message)
    {
        bool is_received = false;
        beast::flat_buffer buffer;
        std::function<void()> read = [&] {
            _websocket->async_read(buffer, [&](boost::system::error_code ec, std::size_t) {
                is_received = !ec && beast::buffers_to_string(buffer.data()) == expected_message;
                buffer.clear();
                if (!ec && !is_received) {
                    read();
                }
            });
        };
        read();
        run();

        // The buffer is destroyed: end the pending read
        if (!is_received) {
            _websocket->next_layer().close();
            run();
        }

        return is_received;
    }

    // False if the client does not end the connection with a close message
    bool wait_close()
    {
        beast::flat_buffer buffer;
        boost::system::error_code read_ec;
        _websocket->async_read(buffer, [&](boost::system::error_code ec, std::size_t) { read_ec = ec; });
        run();

        // The buffer is destroyed: end the pending read
        if (!read_ec) {
            _websocket->next_layer().close();
            run();
        }

        return read_ec == beast::websocket::error::closed;
    }

private:
    void run()
    {
        _ioc.restart();
        _ioc.run_for(test_timeout);
    }

private:
    asio::io_context _ioc;
    asio::ip::tcp::acceptor _acceptor{_ioc, {asio::ip::make_address("127.0.0.1"), 0}};
    std::optional<websocket> _websocket;
};

// --------------------------------------------------------------------------
struct WsReconnectionFixture
{
    // The worker has run all the operations already started by the client
    void wait_worker()
    {
        constexpr int step_count = 3; // An operation may post another one
        for (int step = 0; step < step_count; ++step) {
            std::promise<void> reached;
            app.post([&reached] { reached.set_value(); });
            reached.get_future().wait();
        }
    }

    client_events events; // Used by the callbacks until the end of the application
    step_server server;
    beauty::application app;
    beauty::client client{app};
};

}

// --------------------------------------------------------------------------
// A message sent before the connection waits for it. It is lost while disconnected, but it must
// not block the next ones
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsReconnectionFixture, "Websocket client sends again after a failed message")
{
    client.ws(server.url(), events.make_handler());

    SUBCASE("Sent before the connection") {
        client.ws_send("first");
        wait_worker();

        server.accept();
        REQUIRE(events.wait_connected(1));
        CHECK(server.receive("first"));
    }

    SUBCASE("Sent while disconnected") {
        server.accept();
        REQUIRE(events.wait_connected(1));
        server.reset_connection();
        REQUIRE(events.wait_error());
        client.ws_send("first");
        wait_worker();

        client.ws_connect();
        server.accept();
        REQUIRE(events.wait_connected(2));
    }

    client.ws_send("second");
    CHECK(server.receive("second"));
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsReconnectionFixture, "Websocket client forgets an incomplete message when it connects again")
{
    client.ws(server.url(), events.make_handler());

    constexpr bool is_last_part = false;
    server.accept().write_some(is_last_part, asio::buffer(std::string("incomplete")));
    REQUIRE(events.wait_connected(1));
    server.reset_connection();
    REQUIRE(events.wait_error());

    client.ws_connect();
    server.accept().write(asio::buffer(std::string("complete")));

    CHECK_EQ(events.wait_message(), "complete");
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsReconnectionFixture, "Websocket client is notified when the server closes the connection")
{
    client.ws(server.url(), events.make_handler());
    auto& connection = server.accept();
    REQUIRE(events.wait_connected(1));

    boost::system::error_code ec;
    connection.close(beast::websocket::close_code::normal, ec);

    CHECK(events.wait_disconnected());
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsReconnectionFixture, "Websocket client keeps its connection when it is still open")
{
    client.ws(server.url(), events.make_handler());
    server.accept();
    REQUIRE(events.wait_connected(1));

    client.ws_connect();

    client.ws_send("message");
    CHECK(server.receive("message"));
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsReconnectionFixture, "Websocket client closes its connection after the waiting messages")
{
    client.ws(server.url(), events.make_handler());

    SUBCASE("Once connected") {
        server.accept();
        REQUIRE(events.wait_connected(1));
        client.ws_send("first");
        client.ws_send("last");
        client.ws_close();
        client.ws_close(); // Nothing more to do
    }

    SUBCASE("Before the connection") {
        client.ws_send("last");
        client.ws_close();
        wait_worker();
        server.accept();
    }

    CHECK(server.receive("last"));
    CHECK(server.wait_close());
    CHECK(events.wait_disconnected());
    CHECK_EQ(events.error_count(), 0);

    // This message is lost
    client.ws_send("too late");
    CHECK(events.wait_error());
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsReconnectionFixture, "Websocket client connects again just after closing its connection")
{
    client.ws(server.url(), events.make_handler());
    server.accept();
    REQUIRE(events.wait_connected(1));

    client.ws_close();
    client.ws_connect();
    CHECK(server.wait_close());
    server.accept();
    REQUIRE(events.wait_connected(2));

    client.ws_send("message");
    CHECK(server.receive("message"));
    CHECK_EQ(events.error_count(), 0);
}

// --------------------------------------------------------------------------
// Otherwise the connection seems open, but nothing is received anymore
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsReconnectionFixture, "Websocket client is disconnected by an exception in a callback")
{
    auto handler = events.make_handler();

    SUBCASE("on_connect") {
        handler.on_connect = [](const beauty::ws_context&) { throw std::runtime_error("on_connect error"); };
        client.ws(server.url(), std::move(handler));
        server.accept();
    }

    SUBCASE("on_receive") {
        handler.on_receive = [](const beauty::ws_context&, const char*, std::size_t, bool) {
            throw std::runtime_error("on_receive error");
        };
        client.ws(server.url(), std::move(handler));
        server.accept().write(asio::buffer(std::string("message")));
    }

    SUBCASE("on_error") {
        handler.on_error = [](boost::system::error_code, const char*) {
            throw std::runtime_error("on_error error");
        };
        client.ws(server.url(), std::move(handler));
        server.accept();
        REQUIRE(events.wait_connected(1));
        server.reset_connection();
    }

    CHECK(events.wait_disconnected());

    // Another connection can be opened
    client.ws_connect();
    server.accept();
}

// --------------------------------------------------------------------------
// Default settings of the connections, with a shorter delay than the default one
// --------------------------------------------------------------------------
struct WsIdleFixture
{
    void connect(const std::string& url, std::chrono::milliseconds idle_timeout)
    {
        const auto client = std::make_shared<beauty::websocket_client>(
            app.ioc(), beauty::url(url), events.make_handler());

        auto timeouts = client->timeouts();
        CHECK(timeouts.idle_timeout != beast::websocket::stream_base::none());
        timeouts.idle_timeout = idle_timeout;
        client->timeouts(timeouts);

        app.start();
        client->run();
    }

    client_events events; // Used by the callbacks until the end of the application
    beauty::application app;
};

// --------------------------------------------------------------------------
// As when the network is cut: nothing is received, not even the end of the connection
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsIdleFixture, "Websocket client is disconnected from a silent server")
{
    constexpr auto idle_timeout = std::chrono::milliseconds(200);

    step_server server;
    connect(server.url(), idle_timeout);
    server.accept();
    REQUIRE(events.wait_connected(1));

    CHECK(events.wait_disconnected());
    CHECK_EQ(events.error_count(), 1);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WsIdleFixture, "Websocket client stays connected when the server has nothing to send")
{
    // The server has one second to answer a ping
    constexpr auto idle_timeout = std::chrono::seconds(2);
    constexpr auto idle_duration = std::chrono::seconds(3);

    beauty::application server_app;
    beauty::server server(server_app);
    server.add_route("/").ws({});
    server.listen(0, "127.0.0.1");

    connect("ws://127.0.0.1:" + std::to_string(server.port()) + "/", idle_timeout);
    REQUIRE(events.wait_connected(1));
    std::this_thread::sleep_for(idle_duration);

    CHECK_EQ(events.error_count(), 0);
}

// --------------------------------------------------------------------------
// The server is still connected, but it does not read anything anymore
// --------------------------------------------------------------------------
TEST_CASE("Websocket client does not wait for the server to close the connection")
{
    client_events events;
    step_server server;
    auto handler = events.make_handler();
    bool is_message_sent = false;

    SUBCASE("End of the application") {}

    SUBCASE("Exception in a callback") {
        handler.on_receive = [](const beauty::ws_context&, const char*, std::size_t, bool) {
            throw std::runtime_error("Exception of the user");
        };
        is_message_sent = true;
    }

    std::promise<void> connection_used;
    auto client_ended = std::async(std::launch::async, [&] {
        beauty::application app;
        beauty::client client(app);
        client.ws(server.url(), std::move(handler));
        connection_used.get_future().wait();
        app.stop();
    });

    auto& connection = server.accept();
    CHECK(events.wait_connected(1));
    if (is_message_sent) {
        connection.write(asio::buffer(std::string("message")));

        // Let the client receive it
        constexpr auto receive_duration = std::chrono::milliseconds(200);
        std::this_thread::sleep_for(receive_duration);
    }
    connection_used.set_value();

    CHECK(client_ended.wait_for(test_timeout) == std::future_status::ready);

    // Release the client, if it is still waiting
    server.reset_connection();
}
