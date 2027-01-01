#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;

// --------------------------------------------------------------------------
// Beast requires all the operations on a websocket::stream to be performed
// within the same strand: a write must not start while a read handler of the
// same session is still running on another thread.
//
// The on_receive callback runs inside the read handler. It sends a message, then
// stays blocked: any byte received by the client meanwhile was written by the
// second worker thread, concurrently with the read handler.
// --------------------------------------------------------------------------
TEST_CASE("WebSocket write does not run concurrently with the read handler")
{
    using clock = std::chrono::steady_clock;

    constexpr auto timeout = std::chrono::seconds(2);
    constexpr auto poll_period = std::chrono::milliseconds(10);
    constexpr auto silence_duration = std::chrono::milliseconds(200);

    std::promise<void> message_received;
    std::promise<void> receive_release;
    std::promise<void> session_disconnected;
    auto receive_released = receive_release.get_future();

    // Two workers: one is blocked in on_receive, the other one is free to write
    beauty::application app;
    beauty::server server(app);
    server.concurrency(2);

    beauty::ws_handler handler;
    handler.on_receive = [&](const beauty::ws_context& context, const char*, std::size_t, bool) {
        if (auto session = context.ws_session.lock()) {
            session->send("reply");
        }
        message_received.set_value();
        receive_released.wait_for(timeout);
    };
    handler.on_disconnect = [&](const beauty::ws_context&) { session_disconnected.set_value(); };

    server.add_route("/ws").ws(std::move(handler));
    server.listen(0, "127.0.0.1");

    // Connect the client and send a message
    const asio::ip::tcp::endpoint server_endpoint(
        asio::ip::make_address("127.0.0.1"), server.endpoint().port());

    asio::io_context client_ioc;
    beast::websocket::stream<asio::ip::tcp::socket> client(client_ioc);
    client.next_layer().connect(server_endpoint);
    client.handshake("127.0.0.1", "/ws");
    client.write(asio::buffer(std::string("request")));
    REQUIRE(message_received.get_future().wait_for(timeout) == std::future_status::ready);

    // The read handler is still running: nothing must be sent
    std::this_thread::sleep_for(silence_duration);
    CHECK_MESSAGE(client.next_layer().available() == 0,
        "the reply was written while the read handler was running on another thread");

    // Once the read handler is finished, the reply must reach the client
    receive_release.set_value();
    const auto reply_deadline = clock::now() + timeout;
    while (client.next_layer().available() == 0 && clock::now() < reply_deadline) {
        std::this_thread::sleep_for(poll_period);
    }
    REQUIRE_GT(client.next_layer().available(), 0);

    beast::flat_buffer reply;
    client.read(reply);
    CHECK_EQ(beast::buffers_to_string(reply.data()), "reply");

    // The session uses the server routes: wait for its end before leaving
    client.close(beast::websocket::close_code::normal);
    CHECK(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
}

// --------------------------------------------------------------------------
// send() can be called from any user thread: the messages must be neither lost,
// nor mixed, and the messages of a given thread must stay in order.
// --------------------------------------------------------------------------
TEST_CASE("WebSocket messages sent from several threads")
{
    constexpr auto timeout = std::chrono::seconds(10);
    constexpr int worker_count = 4;
    constexpr int sender_count = 4;
    static constexpr int messages_per_sender = 500;
    constexpr std::size_t message_count = sender_count * messages_per_sender;

    std::promise<std::weak_ptr<beauty::websocket_session>> session_connected;
    std::promise<void> session_disconnected;

    beauty::application app;
    beauty::server server(app);
    server.concurrency(worker_count);

    beauty::ws_handler handler;
    handler.on_connect = [&](const beauty::ws_context& context) {
        session_connected.set_value(context.ws_session);
    };
    handler.on_disconnect = [&](const beauty::ws_context&) { session_disconnected.set_value(); };

    server.add_route("/ws").ws(std::move(handler));
    server.listen(0, "127.0.0.1");

    // Connect the client
    const asio::ip::tcp::endpoint server_endpoint(
        asio::ip::make_address("127.0.0.1"), server.endpoint().port());

    asio::io_context client_ioc;
    beast::websocket::stream<asio::ip::tcp::socket> client(client_ioc);
    client.next_layer().connect(server_endpoint);
    client.handshake("127.0.0.1", "/ws");

    auto connection = session_connected.get_future();
    REQUIRE(connection.wait_for(timeout) == std::future_status::ready);
    const auto weak_session = connection.get();

    // Each sender numbers its messages: "<sender> <number>"
    std::vector<std::thread> senders;
    for (int sender = 0; sender < sender_count; ++sender) {
        senders.emplace_back([&weak_session, sender] {
            for (int number = 0; number < messages_per_sender; ++number) {
                if (auto session = weak_session.lock()) {
                    session->send(std::to_string(sender) + " " + std::to_string(number));
                }
            }
        });
    }

    // Receive all the messages, or stop on timeout
    std::vector<std::string> messages;
    beast::flat_buffer buffer;
    std::function<void()> read_next = [&] {
        client.async_read(buffer, [&](boost::system::error_code ec, std::size_t) {
            if (ec) {
                return;
            }
            messages.push_back(beast::buffers_to_string(buffer.data()));
            buffer.consume(buffer.size());

            if (messages.size() < message_count) {
                read_next();
            }
        });
    };
    read_next();
    client_ioc.run_for(timeout);

    for (auto& sender : senders) {
        sender.join();
    }
    REQUIRE_EQ(messages.size(), message_count);

    // Each message must be the next one expected from its sender
    std::vector<int> next_numbers(sender_count, 0);
    int unexpected_messages = 0;
    for (const auto& message : messages) {
        std::istringstream stream(message);
        int sender = -1;
        int number = -1;
        stream >> sender >> number;

        const bool is_known_sender = sender >= 0 && sender < sender_count;
        if (!is_known_sender || number != next_numbers[sender]) {
            ++unexpected_messages;
            continue;
        }
        ++next_numbers[sender];
    }
    CHECK_EQ(unexpected_messages, 0);

    // The session uses the server routes: wait for its end before leaving
    client.close(beast::websocket::close_code::normal);
    CHECK(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
}
