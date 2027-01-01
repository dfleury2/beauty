#include <doctest/doctest.h>

#if BEAUTY_ENABLE_OPENSSL

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace {

std::string
read_certificate_file(const std::string& filename)
{
    std::ifstream file(std::string(BEAUTY_TEST_CERTIFICATES_DIR) + "/" + filename);

    return {std::istreambuf_iterator<char>(file), {}};
}

beauty::certificates
make_certificates()
{
    beauty::certificates certificates;
    certificates.certificat_chain = read_certificate_file("certificat.pem");
    certificates.private_key = read_certificate_file("private_key.pem");

    return certificates;
}

}

// --------------------------------------------------------------------------
// Handshake, reads and postponed writes of several TLS connections, with more
// than one worker thread. The body is large enough to need many TLS records,
// so many partial writes for each response.
// --------------------------------------------------------------------------
TEST_CASE("HTTPS postponed responses completed from user threads")
{
    constexpr int worker_count = 4;
    constexpr int client_count = 4;
    constexpr int requests_per_client = 5;
    constexpr std::size_t body_size = 1024 * 1024;
    constexpr double request_timeout = 10.0; // seconds
    constexpr auto processing_duration = std::chrono::milliseconds(20);

    beauty::certificates certificates;
    certificates.certificat_chain = read_certificate_file("certificat.pem");
    certificates.private_key = read_certificate_file("private_key.pem");
    REQUIRE_FALSE(certificates.certificat_chain.empty());
    REQUIRE_FALSE(certificates.private_key.empty());

    const std::string expected_body(body_size, 'x');

    asio::thread_pool user_threads(worker_count);
    beauty::application app(std::move(certificates));
    beauty::server server(app);
    server.concurrency(worker_count);

    // The delay lets the route finish before the completion
    server.add_route("/postponed")
        .get([&](const beauty::request&, beauty::response& res) {
            res.postpone();
            asio::post(user_threads, [&expected_body, &res, processing_duration] {
                std::this_thread::sleep_for(processing_duration);
                res.body() = expected_body;
                res.done();
            });
        });
    server.listen(0, "127.0.0.1");

    const std::string url =
        "https://127.0.0.1:" + std::to_string(server.port()) + "/postponed";

    // Each client sends its requests one by one, on the same connection
    std::atomic<int> valid_responses{0};
    std::vector<std::thread> client_threads;
    for (int client_index = 0; client_index < client_count; ++client_index) {
        client_threads.emplace_back([&] {
            app.client_ssl_context().set_verify_mode(asio::ssl::verify_none); // Self-signed certificate
            beauty::client client(app);

            for (int request_index = 0; request_index < requests_per_client; ++request_index) {
                std::promise<bool> response_valid;
                client.get_before(request_timeout, url,
                    [&](boost::system::error_code ec, beauty::response&& response) {
                        response_valid.set_value(
                            !ec && response.is_status_ok() && response.body() == expected_body);
                    });

                if (response_valid.get_future().get()) {
                    ++valid_responses;
                }
            }
        });
    }

    for (auto& client_thread : client_threads) {
        client_thread.join();
    }
    user_threads.join();

    CHECK_EQ(valid_responses, client_count * requests_per_client);
}

// --------------------------------------------------------------------------
// A WebSocket upgrade on a HTTPS server (wss://) must stay inside the TLS
// connection: the handshake response and the messages have to be encrypted.
// --------------------------------------------------------------------------
TEST_CASE("WebSocket over TLS")
{
    constexpr auto timeout = std::chrono::seconds(2);

    beauty::certificates certificates;
    certificates.certificat_chain = read_certificate_file("certificat.pem");
    certificates.private_key = read_certificate_file("private_key.pem");
    REQUIRE_FALSE(certificates.certificat_chain.empty());
    REQUIRE_FALSE(certificates.private_key.empty());

    std::promise<void> session_disconnected;

    beauty::application app(std::move(certificates));
    beauty::server server(app);

    beauty::ws_handler handler;
    handler.on_receive = [](const beauty::ws_context& context, const char* data, std::size_t size, bool) {
        if (auto session = context.ws_session.lock()) {
            session->send("echo " + std::string(data, size));
        }
    };
    handler.on_disconnect = [&](const beauty::ws_context&) { session_disconnected.set_value(); };

    server.add_route("/ws").ws(std::move(handler));
    server.listen(0, "127.0.0.1");

    // Every client operation is asynchronous, to be bounded by the timeout
    asio::io_context client_ioc;
    boost::system::error_code client_error;
    const auto on_complete = [&client_error](boost::system::error_code ec, std::size_t = 0) {
        client_error = ec;
    };
    const auto run_operation = [&] {
        client_error = asio::error::timed_out;
        client_ioc.restart();
        client_ioc.run_for(timeout);
    };

    // Open the TLS connection
    const asio::ip::tcp::endpoint server_endpoint(
        asio::ip::make_address("127.0.0.1"), server.endpoint().port());

    asio::ssl::context client_context(asio::ssl::context::tls_client);
    client_context.set_verify_mode(asio::ssl::verify_none);

    beast::websocket::stream<asio::ssl::stream<asio::ip::tcp::socket>> client(
        client_ioc, client_context);
    client.next_layer().next_layer().connect(server_endpoint);

    client.next_layer().async_handshake(asio::ssl::stream_base::client, on_complete);
    run_operation();
    REQUIRE_MESSAGE(!client_error, "TLS handshake: ", client_error.message());

    // Upgrade it to WebSocket
    client.async_handshake("127.0.0.1", "/ws", on_complete);
    run_operation();
    CHECK_MESSAGE(!client_error, "WebSocket handshake: ", client_error.message());

    // Exchange a message
    if (!client_error) {
        client.async_write(asio::buffer(std::string_view("request")), on_complete);
        run_operation();
        CHECK_MESSAGE(!client_error, "write: ", client_error.message());

        beast::flat_buffer reply;
        client.async_read(reply, on_complete);
        run_operation();
        CHECK_MESSAGE(!client_error, "read: ", client_error.message());
        CHECK_EQ(beast::buffers_to_string(reply.data()), "echo request");
    }

    // The session uses the server routes: wait for its end before leaving
    client.next_layer().next_layer().close();
    CHECK(session_disconnected.get_future().wait_for(timeout) == std::future_status::ready);
}

// --------------------------------------------------------------------------
TEST_CASE("HTTPS asynchronous requests to several hosts")
{
    constexpr auto timeout = std::chrono::seconds(5);

    beauty::application first_app(make_certificates());
    beauty::server first_server(first_app);
    first_server.add_route("/").get([](const beauty::request&, beauty::response& res) {
        res.body() = "first";
    });
    first_server.listen(0, "127.0.0.1");

    beauty::application second_app(make_certificates());
    beauty::server second_server(second_app);
    second_server.add_route("/").get([](const beauty::request&, beauty::response& res) {
        res.body() = "second";
    });
    second_server.listen(0, "127.0.0.1");

    // The same client is used for both servers
    beauty::application client_app;
    client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none); // Self-signed certificate
    beauty::client client(client_app);
    const auto get = [&client, timeout](const beauty::server& server) {
        std::promise<std::string> body;
        client.get_before(timeout, "https://127.0.0.1:" + std::to_string(server.port()) + "/",
            [&body](boost::system::error_code ec, beauty::response&& response) {
                body.set_value(ec ? ec.message() : response.body());
            });

        return body.get_future().get();
    };

    CHECK_EQ(get(first_server), "first");
    CHECK_EQ(get(second_server), "second");
    CHECK_EQ(get(first_server), "first");
}

// --------------------------------------------------------------------------
// A client which does not follow the TLS protocol must not keep its connection
// --------------------------------------------------------------------------
TEST_CASE("Inactive TLS connections are closed")
{
    constexpr auto server_timeout = std::chrono::milliseconds(300);
    constexpr auto max_duration = std::chrono::seconds(3);

    beauty::application server_app(make_certificates());
    beauty::server server(server_app);
    server.timeout(server_timeout);
    server.add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "alive";
    });
    server.listen(0, "127.0.0.1");

    asio::io_context client_ioc;
    asio::ssl::context client_context{asio::ssl::context::tls_client};
    asio::ssl::stream<asio::ip::tcp::socket> client(client_ioc, client_context);
    auto& socket = client.next_layer();
    socket.connect(asio::ip::tcp::endpoint(
        asio::ip::make_address("127.0.0.1"), server.endpoint().port()));

    SUBCASE("No handshake") {
    }

    SUBCASE("No answer to the TLS shutdown") {
        client.handshake(asio::ssl::stream_base::client);
        asio::write(client, asio::buffer(
            std::string("GET / HTTP/1.1\r\nHost: beauty\r\nConnection: close\r\n\r\n")));
    }

    // Read the raw bytes until the server closes the connection
    bool is_closed = false;
    std::string received;
    asio::async_read(socket, asio::dynamic_buffer(received),
        [&is_closed](boost::system::error_code, std::size_t) { is_closed = true; });
    client_ioc.run_for(max_duration);
    CHECK(is_closed);
}

// --------------------------------------------------------------------------
// Many clients close the TCP connection without ending the TLS session: this is
// only an error in the middle of a request
// --------------------------------------------------------------------------
TEST_CASE("TLS connections closed by the client")
{
    beauty::application server_app(make_certificates());
    beauty::server server(server_app);
    server.add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "alive";
    });
    server.listen(0, "127.0.0.1");

    std::string request;
    bool is_error_expected = false;
    SUBCASE("Without request") {
    }
    SUBCASE("After a response") {
        request = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
    }
    SUBCASE("After a response closing the connection") {
        request = "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n";
    }
    SUBCASE("In the middle of a request") {
        request = "GET / HTTP/1.1\r\nHost";
        is_error_expected = true;
    }

    // Read the errors reported by the server
    std::ostringstream errors;
    auto* previous_buffer = std::cerr.rdbuf(errors.rdbuf());

    asio::io_context client_ioc;
    asio::ssl::context client_context(asio::ssl::context::tls_client);
    asio::ssl::stream<asio::ip::tcp::socket> client(client_ioc, client_context);
    auto& socket = client.next_layer();
    socket.connect(asio::ip::tcp::endpoint(
        asio::ip::make_address("127.0.0.1"), server.endpoint().port()));

    boost::system::error_code ec;
    client.handshake(asio::ssl::stream_base::client, ec);
    asio::write(client, asio::buffer(request), ec);
    if (!request.empty() && !is_error_expected) {
        beast::flat_buffer buffer;
        beast::http::response<beast::http::string_body> response;
        beast::http::read(client, buffer, response, ec);
    }

    // Close only our side, then wait for the end of the server session
    socket.shutdown(asio::ip::tcp::socket::shutdown_send, ec);
    std::string remaining;
    asio::read(socket, asio::dynamic_buffer(remaining), ec);
    server_app.stop();
    std::cerr.rdbuf(previous_buffer);

    CHECK_EQ(ec, asio::error::eof);
    INFO("Server errors: ", errors.str());
    CHECK_EQ(errors.str().empty(), !is_error_expected);
}

// --------------------------------------------------------------------------
// The server sends an interim response, then the final one
// --------------------------------------------------------------------------
TEST_CASE("HTTPS request with Expect: 100-continue")
{
    constexpr auto timeout = std::chrono::seconds(5);

    beauty::application server_app(make_certificates());
    beauty::server server(server_app);
    server.add_route("/echo").post([](const beauty::request& request, beauty::response& response) {
        response.body() = request.body();
    });
    server.listen(0, "127.0.0.1");

    beauty::application client_app;
    client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none); // Self-signed certificate
    beauty::client client(client_app);

    beauty::request request;
    request.method(beast::http::verb::post);
    request.set(beast::http::field::expect, "100-continue");
    request.body() = "hello";
    const auto [ec, response] = client.send_request(std::move(request), timeout,
        "https://127.0.0.1:" + std::to_string(server.port()) + "/echo");

    CHECK_FALSE(ec);
    CHECK_EQ(response.body(), "hello");
}

// --------------------------------------------------------------------------
// A new connection needs a new TLS session, whatever the reason why the
// previous one has been closed
// --------------------------------------------------------------------------
TEST_CASE("HTTPS client reconnection")
{
    constexpr int worker_count = 2;
    constexpr auto timeout = std::chrono::seconds(5);
    constexpr auto short_timeout = std::chrono::milliseconds(100);
    constexpr auto slow_duration = std::chrono::milliseconds(300);

    beauty::application server_app(make_certificates());
    beauty::server server(server_app);
    server.concurrency(worker_count);
    server.add_route("/").get([](const beauty::request&, beauty::response& res) {
        res.body() = "alive";
    });
    server.add_route("/slow").get([slow_duration](const beauty::request&, beauty::response&) {
        std::this_thread::sleep_for(slow_duration);
    });
    server.listen(0, "127.0.0.1");

    beauty::application client_app;
    client_app.client_ssl_context().set_verify_mode(asio::ssl::verify_none); // Self-signed certificate
    beauty::client client(client_app);
    const auto get = [&](const std::string& path, const beauty::duration& duration, bool keep_alive) {
        beauty::request request;
        request.method(beast::http::verb::get);
        request.keep_alive(keep_alive);

        std::promise<std::string> body;
        client.send_request(std::move(request), duration,
            "https://127.0.0.1:" + std::to_string(server.port()) + path,
            [&body](boost::system::error_code ec, beauty::response&& response) {
                body.set_value(ec ? "error: " + ec.message() : response.body());
            });

        return body.get_future().get();
    };

    SUBCASE("After a response closing the connection") {
        CHECK_EQ(get("/", timeout, false), "alive");
        CHECK_EQ(get("/", timeout, false), "alive");
        CHECK_EQ(get("/", timeout, true), "alive");
    }

    SUBCASE("After a timeout") {
        CHECK_EQ(get("/", timeout, true), "alive");
        CHECK_NE(get("/slow", short_timeout, true), "alive");
        CHECK_EQ(get("/", timeout, true), "alive");
    }
}

// --------------------------------------------------------------------------
// The application may live longer than the server: the connections still open
// must be closed with the server, without using its routes afterwards
// --------------------------------------------------------------------------
TEST_CASE("TLS connections still open when the server is destroyed")
{
    constexpr auto timeout = std::chrono::seconds(2);

    std::promise<void> connected;
    int disconnect_count = 0;

    std::optional<beauty::application> app(std::in_place, make_certificates());
    std::optional<beauty::server> server(std::in_place, *app);
    beauty::ws_handler handler;
    handler.on_connect = [&connected](const beauty::ws_context&) { connected.set_value(); };
    handler.on_disconnect = [&disconnect_count](const beauty::ws_context&) { ++disconnect_count; };
    server->add_route("/ws").ws(std::move(handler));
    server->listen(0, "127.0.0.1");
    const asio::ip::tcp::endpoint endpoint(
        asio::ip::make_address("127.0.0.1"), server->endpoint().port());

    // An HTTPS connection waiting for its next request, and a WebSocket
    asio::io_context client_ioc;
    asio::ssl::context client_context(asio::ssl::context::tls_client);
    asio::ssl::stream<asio::ip::tcp::socket> https_client(client_ioc, client_context);
    https_client.next_layer().connect(endpoint);
    https_client.handshake(asio::ssl::stream_base::client);

    beast::websocket::stream<asio::ssl::stream<asio::ip::tcp::socket>> ws_client(client_ioc, client_context);
    beast::get_lowest_layer(ws_client).connect(endpoint);
    ws_client.next_layer().handshake(asio::ssl::stream_base::client);
    ws_client.handshake("127.0.0.1", "/ws");
    REQUIRE(connected.get_future().wait_for(timeout) == std::future_status::ready);

    // Closed with the server, even if the application is started again
    server.reset();
    CHECK_EQ(disconnect_count, 1);
    app->start();

    char byte = 0;
    boost::system::error_code ec;
    https_client.read_some(asio::buffer(&byte, sizeof(byte)), ec);
    CHECK(ec);
    beast::flat_buffer buffer;
    ws_client.read(buffer, ec);
    CHECK(ec);

    app.reset();
    CHECK_EQ(disconnect_count, 1);
}

// --------------------------------------------------------------------------
// The global application keeps its first configuration: without certificates,
// the server would accept unencrypted connections
// --------------------------------------------------------------------------
TEST_CASE("Server with certificates refuses a global application without TLS")
{
    // Already created, by a timer or a client for example
    REQUIRE_FALSE(beauty::application::Instance().is_ssl_activated());

    CHECK_THROWS_AS(beauty::server{make_certificates()}, std::runtime_error);
}

#endif
