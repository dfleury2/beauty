#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace asio = boost::asio;

namespace {

// What the scripted server does when it receives a request
enum class reaction { answer, answer_only_once, answer_with_early_hints, stay_silent, close, send_partial_response };

// --------------------------------------------------------------------------
// Server following a script: one reaction for each connection, the last one is
// used for all the next connections
// --------------------------------------------------------------------------
class scripted_server
{
public:
    explicit scripted_server(std::vector<reaction> script) :
        _script(std::move(script))
    {
        accept();
        _thread = std::thread([this] { _ioc.run(); });
    }

    ~scripted_server() { stop(); }

    // Must be called before reading what has been received
    void stop()
    {
        _ioc.stop();
        if (_thread.joinable()) {
            _thread.join();
        }
    }

    int port() const { return _acceptor.local_endpoint().port(); }
    const std::string& received() const { return _received; }

private:
    struct connection
    {
        asio::ip::tcp::socket socket;
        reaction on_request;
        std::string buffer = std::string(1024, '\0');
        bool is_answered = false;
    };

    void accept()
    {
        _acceptor.async_accept([this](boost::system::error_code ec, asio::ip::tcp::socket socket) {
            if (ec) {
                return;
            }

            const auto script_index = std::min(_connection_count, _script.size() - 1);
            ++_connection_count;
            read(std::make_shared<connection>(connection{std::move(socket), _script[script_index]}));
            accept();
        });
    }

    void read(const std::shared_ptr<connection>& client)
    {
        client->socket.async_read_some(asio::buffer(client->buffer),
            [this, client](boost::system::error_code ec, std::size_t size) {
                if (ec) {
                    return;
                }
                _received.append(client->buffer, 0, size);

                react(client);
            });
    }

    void react(const std::shared_ptr<connection>& client)
    {
        const std::string header = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n";
        boost::system::error_code ignored;

        switch (client->on_request) {
        case reaction::answer:
            asio::write(client->socket, asio::buffer(header + "alive"), ignored);
            break;
        case reaction::answer_only_once:
            if (client->is_answered) {
                client->socket.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
                return;
            }
            asio::write(client->socket, asio::buffer(header + "alive"), ignored);
            client->is_answered = true;
            break;
        case reaction::answer_with_early_hints:
            asio::write(client->socket,
                asio::buffer("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\n\r\n"
                    "HTTP/1.1 199 Unknown\r\n\r\n"
                    + header + "alive"), ignored);
            break;
        case reaction::stay_silent:
            break;
        case reaction::close:
            client->socket.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
            return;
        case reaction::send_partial_response:
            asio::write(client->socket, asio::buffer(header + "al"), ignored);
            client->socket.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
            return;
        }

        read(client);
    }

private:
    asio::io_context _ioc;
    asio::ip::tcp::acceptor _acceptor{_ioc,
        asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0)};
    std::vector<reaction> _script;
    std::size_t _connection_count = 0;
    std::string _received;
    std::thread _thread;
};

constexpr auto test_timeout = std::chrono::seconds(5);

// Give the response body or the error message
using body_promise = std::promise<std::string>;

beauty::client::client_cb
set_body(const std::shared_ptr<body_promise>& body)
{
    return [body](boost::system::error_code ec, beauty::response&& response) {
        body->set_value(ec ? "error: " + ec.message() : response.body());
    };
}

std::string
wait(const std::shared_ptr<body_promise>& body)
{
    auto result = body->get_future();
    if (result.wait_for(test_timeout) != std::future_status::ready) {
        return "never completed";
    }

    return result.get();
}

bool
is_error(const std::string& body)
{
    return body.rfind("error: ", 0) == 0;
}

std::string
make_url(int port, const std::string& path = "/")
{
    return "http://127.0.0.1:" + std::to_string(port) + path;
}

}

// --------------------------------------------------------------------------
TEST_CASE("Client request sent from the callback of another one")
{
    beauty::application client_app;
    beauty::client client(client_app);
    const auto body = std::make_shared<body_promise>();

    SUBCASE("After a response") {
        scripted_server server({reaction::answer});
        client.get(make_url(server.port()), [&](boost::system::error_code, beauty::response&&) {
            client.get(make_url(server.port()), set_body(body));
        });
        CHECK_EQ(wait(body), "alive");
    }

    SUBCASE("After an error") {
        scripted_server server({reaction::send_partial_response, reaction::answer});
        client.get(make_url(server.port()), [&](boost::system::error_code, beauty::response&&) {
            client.get(make_url(server.port()), set_body(body));
        });
        CHECK_EQ(wait(body), "alive");
    }
}

// --------------------------------------------------------------------------
TEST_CASE("Client requests go on after a connection failure")
{
    beauty::application client_app;
    beauty::client client(client_app);

    // Nobody listens on this port yet
    int port = 0;
    {
        beauty::application unused_app;
        beauty::server unused_server(unused_app);
        unused_server.listen(0, "127.0.0.1");
        port = unused_server.port();
    }

    const auto refused_body = std::make_shared<body_promise>();
    client.get(make_url(port), set_body(refused_body));
    CHECK(is_error(wait(refused_body)));

    // The server is started afterwards
    beauty::application server_app;
    beauty::server server(server_app);
    server.add_route("/").get([](const beauty::request&, beauty::response& res) {
        res.body() = "alive";
    });
    server.listen(port, "127.0.0.1");

    const auto body = std::make_shared<body_promise>();
    client.get(make_url(port), set_body(body));
    CHECK_EQ(wait(body), "alive");
}

// --------------------------------------------------------------------------
TEST_CASE("Client requests go on after a broken response")
{
    scripted_server server({reaction::send_partial_response, reaction::answer});
    beauty::application client_app;
    beauty::client client(client_app);

    // The second request is already waiting when the first one fails
    const auto broken_body = std::make_shared<body_promise>();
    const auto body = std::make_shared<body_promise>();
    client.get(make_url(server.port()), set_body(broken_body));
    client.get(make_url(server.port()), set_body(body));

    CHECK(is_error(wait(broken_body)));
    CHECK_EQ(wait(body), "alive");
}

// --------------------------------------------------------------------------
TEST_CASE("Client requests go on after an exception in a callback")
{
    scripted_server server({reaction::answer});
    beauty::application client_app;
    beauty::client client(client_app);

    // The second request is already waiting when the callback of the first one is called
    const auto body = std::make_shared<body_promise>();
    client.get(make_url(server.port()), [](boost::system::error_code, beauty::response&&) {
        throw std::runtime_error("client callback error");
    });
    client.get(make_url(server.port()), set_body(body));

    CHECK_EQ(wait(body), "alive");
}

// --------------------------------------------------------------------------
TEST_CASE("Client request with a timeout of several weeks, in seconds")
{
    // Volatile: the compiler may hide an overflow when it knows the value
    const volatile double thirty_days = 30.0 * 24 * 3600;

    scripted_server server({reaction::answer});
    beauty::application client_app;
    beauty::client client(client_app);

    const auto body = std::make_shared<body_promise>();
    client.get_before(thirty_days, make_url(server.port()), set_body(body));

    CHECK_EQ(wait(body), "alive");
}

// --------------------------------------------------------------------------
TEST_CASE("Client request fails when the server always closes the connection")
{
    scripted_server server({reaction::close});
    beauty::application client_app;
    beauty::client client(client_app);

    const auto body = std::make_shared<body_promise>();
    client.get(make_url(server.port()), set_body(body));
    CHECK(is_error(wait(body)));
}

// --------------------------------------------------------------------------
TEST_CASE("Client requests go on after a timeout")
{
    constexpr auto short_timeout = std::chrono::milliseconds(100);
    constexpr auto long_timeout = std::chrono::milliseconds(400);

    scripted_server server({reaction::stay_silent, reaction::answer});
    beauty::application client_app;
    beauty::client client(client_app);

    // The second request expires while it is waiting for the first one
    const auto silent_body = std::make_shared<body_promise>();
    const auto expired_body = std::make_shared<body_promise>();
    const auto body = std::make_shared<body_promise>();
    client.get_before(long_timeout, make_url(server.port(), "/silent"), set_body(silent_body));
    client.get_before(short_timeout, make_url(server.port(), "/expired"), set_body(expired_body));
    client.get(make_url(server.port(), "/last"), set_body(body));

    CHECK(is_error(wait(expired_body)));
    CHECK(is_error(wait(silent_body)));
    CHECK_EQ(wait(body), "alive");

    // A request reported as failed must not be sent later
    server.stop();
    CHECK_EQ(server.received().find("/expired"), std::string::npos);
}

// --------------------------------------------------------------------------
// The server may have handled the request before closing the connection: only the
// idempotent ones can be sent again, see RFC 9110, 9.2.2
// --------------------------------------------------------------------------
TEST_CASE("Client does not send a POST request again")
{
    scripted_server server({reaction::answer_only_once, reaction::answer});

    beauty::application app;
    beauty::client client(app);

    const auto first_body = std::make_shared<body_promise>();
    client.get(make_url(server.port()), set_body(first_body));
    REQUIRE_EQ(wait(first_body), "alive");

    const auto post_body = std::make_shared<body_promise>();
    client.post(make_url(server.port(), "/pay"), set_body(post_body));
    CHECK(is_error(wait(post_body)));

    app.stop();
    server.stop();

    const auto& received = server.received();
    const auto first_post = received.find("POST /pay");
    REQUIRE_NE(first_post, std::string::npos);
    CHECK_EQ(received.find("POST /pay", first_post + 1), std::string::npos);
}

// --------------------------------------------------------------------------
TEST_CASE("Client sends a GET request again")
{
    scripted_server server({reaction::answer_only_once, reaction::answer});

    beauty::application app;
    beauty::client client(app);

    for (const auto* path : {"/first", "/second"}) {
        const auto body = std::make_shared<body_promise>();
        client.get(make_url(server.port(), path), set_body(body));

        INFO("Path ", path);
        CHECK_EQ(wait(body), "alive");
    }

    app.stop();
}

// --------------------------------------------------------------------------
// The interim responses (1xx) come before the final one, see RFC 9110, 15.2
// --------------------------------------------------------------------------
TEST_CASE("Client ignores the interim responses")
{
    constexpr int request_count = 2;
    scripted_server server({reaction::answer_with_early_hints});

    beauty::application app;
    beauty::client client(app);

    for (int request_index = 0; request_index < request_count; ++request_index) {
        const auto body = std::make_shared<body_promise>();
        client.get(make_url(server.port()), set_body(body));

        INFO("Request ", request_index);
        CHECK_EQ(wait(body), "alive");
    }

    app.stop();
}
