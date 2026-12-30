#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <chrono>
#include <future>
#include <optional>
#include <string>
#include <thread>

namespace asio = boost::asio;
namespace beast = boost::beast;

// --------------------------------------------------------------------------
// The application, and its io_context, may live longer than the server: this is
// always the case with the default application. The connections still open when
// the server is destroyed must not use its routes afterwards.
// --------------------------------------------------------------------------
struct ServerLifetimeFixture
{
    ServerLifetimeFixture()
    {
        app.emplace();
        server.emplace(*app);
    }

    asio::ip::tcp::endpoint listen()
    {
        server->listen(0, "127.0.0.1");

        return {asio::ip::make_address("127.0.0.1"),
            static_cast<asio::ip::port_type>(server->endpoint().port())};
    }

    // Send a request on an open connection, the response is empty if the server closed it
    static std::string get(asio::ip::tcp::socket& client)
    {
        constexpr auto timeout = std::chrono::seconds(2);

        beast::http::request<beast::http::empty_body> request{beast::http::verb::get, "/", 11};
        request.set(beast::http::field::host, "127.0.0.1");
        boost::system::error_code ec;
        beast::http::write(client, request, ec);

        beast::flat_buffer buffer;
        beast::http::response<beast::http::string_body> response;
        beast::http::async_read(client, buffer, response, [](boost::system::error_code, std::size_t) {});
        auto& client_ioc = static_cast<asio::io_context&>(client.get_executor().context());
        client_ioc.restart();
        client_ioc.run_for(timeout);

        // Never leave a pending read on the local variables
        if (!client_ioc.stopped()) {
            client.close();
            client_ioc.run();
        }

        return response.body();
    }

    static constexpr auto timeout = std::chrono::seconds(2);

    std::optional<beauty::application> app;
    std::optional<beauty::server> server;
    asio::io_context client_ioc;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ServerLifetimeFixture, "WebSocket still open when the server is destroyed")
{
    std::promise<void> connected;
    int disconnect_count = 0;

    beauty::ws_handler handler;
    handler.on_connect = [&connected](const beauty::ws_context&) { connected.set_value(); };
    handler.on_disconnect = [&disconnect_count](const beauty::ws_context&) { ++disconnect_count; };
    server->add_route("/ws").ws(std::move(handler));

    beast::websocket::stream<asio::ip::tcp::socket> client(client_ioc);
    client.next_layer().connect(listen());
    client.handshake("127.0.0.1", "/ws");
    REQUIRE(connected.get_future().wait_for(timeout) == std::future_status::ready);

    // The user is notified while its route still exists
    server.reset();
    CHECK_EQ(disconnect_count, 1);

    // And only once
    app.reset();
    CHECK_EQ(disconnect_count, 1);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ServerLifetimeFixture, "HTTP connection still open when the server is destroyed")
{
    server->add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "first server";
    });

    asio::ip::tcp::socket client(client_ioc);
    client.connect(listen());
    REQUIRE_EQ(get(client), "first server");

    // Another server starts the same application again
    server.reset();
    server.emplace(*app);
    server->add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "second server";
    });
    listen();

    // The connection belongs to the first server
    CHECK_EQ(get(client), "");
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ServerLifetimeFixture, "Response completed after the destruction of the server")
{
    std::promise<beauty::response*> postponed;
    server->add_route("/").get([&postponed](const beauty::request&, beauty::response& response) {
        response.postpone();
        postponed.set_value(&response);
    });

    asio::ip::tcp::socket client(client_ioc);
    client.connect(listen());
    asio::write(client, asio::buffer(std::string("GET / HTTP/1.1\r\nHost: beauty\r\n\r\n")));
    auto response = postponed.get_future();
    REQUIRE(response.wait_for(timeout) == std::future_status::ready);

    server.reset();
    server.emplace(*app);
    listen();
    response.get()->done();

    // Nothing is sent, and the connection is closed
    std::string received;
    boost::system::error_code ec;
    asio::read(client, asio::dynamic_buffer(received), ec);
    CHECK(ec);
    CHECK_EQ(received, "");
}

// --------------------------------------------------------------------------
// The io_context of the user is run by the test: the operations finish while
// the server exists, but their handlers are only run after its destruction
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ServerLifetimeFixture, "Handlers run after the destruction of the server")
{
    constexpr auto network_delay = std::chrono::milliseconds(100);

    asio::io_context server_ioc;
    server.reset();
    app.reset();
    app.emplace(server_ioc);
    server.emplace(*app);

    int call_count = 0;
    server->add_route("/").get([&call_count](const beauty::request&, beauty::response&) {
        ++call_count;
    });
    beauty::ws_handler handler;
    handler.on_receive = [&call_count](const beauty::ws_context&, const char*, std::size_t, bool) {
        ++call_count;
    };
    server->add_route("/ws").ws(std::move(handler));
    const auto endpoint = listen();

    SUBCASE("Connection accepted") {
        asio::ip::tcp::socket client(client_ioc);
        client.connect(endpoint);
        std::this_thread::sleep_for(network_delay);

        server.reset();
        server_ioc.run_for(network_delay);
    }

    SUBCASE("Request received") {
        asio::ip::tcp::socket client(client_ioc);
        client.connect(endpoint);
        server_ioc.run_for(network_delay);
        asio::write(client, asio::buffer(std::string("GET / HTTP/1.1\r\nHost: beauty\r\n\r\n")));
        std::this_thread::sleep_for(network_delay);

        server.reset();
        server_ioc.run_for(network_delay);
    }

    SUBCASE("WebSocket message received") {
        beast::websocket::stream<asio::ip::tcp::socket> client(client_ioc);
        client.next_layer().connect(endpoint);
        auto handshake = std::async(std::launch::async, [&client] { client.handshake("beauty", "/ws"); });
        while (handshake.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            server_ioc.run_for(network_delay);
        }
        handshake.get();
        client.write(asio::buffer(std::string("message")));
        std::this_thread::sleep_for(network_delay);

        server.reset();
        server_ioc.run_for(network_delay);
    }

    CHECK_EQ(call_count, 0);

    // The connections use the io_context of the test
    app.reset();
}
