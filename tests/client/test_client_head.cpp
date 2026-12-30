#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <chrono>
#include <string>
#include <thread>
#include <utility>

namespace asio = boost::asio;
namespace beast = boost::beast;

// --------------------------------------------------------------------------
static beauty::client::client_response send_head(asio::ip::port_type port)
{
    constexpr auto timeout = std::chrono::seconds(1);

    beauty::request request;
    request.method(beast::http::verb::head);

    return beauty::client().send_request(std::move(request), timeout,
        "http://127.0.0.1:" + std::to_string(port) + "/");
}

// --------------------------------------------------------------------------
// The size of the body is announced, but the body is never sent
// --------------------------------------------------------------------------
TEST_CASE("The client does not wait for the body of a HEAD response")
{
    asio::io_context ioc;
    asio::ip::tcp::acceptor acceptor(ioc, {asio::ip::make_address("127.0.0.1"), 0});
    const auto port = acceptor.local_endpoint().port();

    // Keep the connection open until the client closes it
    std::thread server([&acceptor, &ioc] {
        boost::system::error_code ec;
        asio::ip::tcp::socket socket(ioc);
        acceptor.accept(socket, ec);

        beast::flat_buffer buffer;
        beast::http::request<beast::http::empty_body> request;
        beast::http::read(socket, buffer, request, ec);
        asio::write(socket, asio::buffer(std::string("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n")), ec);
        beast::http::read(socket, buffer, request, ec);
    });

    const auto [ec, response] = send_head(port);
    server.join();

    CHECK_FALSE(ec);
    CHECK_EQ(response.result(), beast::http::status::ok);
    CHECK_EQ(std::string(response[beast::http::field::content_length]), "5");
    CHECK(response.body().empty());
}

// --------------------------------------------------------------------------
TEST_CASE("HEAD request from a Beauty client to a Beauty server")
{
    beauty::application app;
    beauty::server server(app);
    server.add_route("/").get([](const beauty::request&, beauty::response&) {});
    server.listen(0, "127.0.0.1");

    const auto [ec, response] = send_head(static_cast<asio::ip::port_type>(server.port()));

    CHECK_FALSE(ec);
    CHECK_EQ(response.result(), beast::http::status::method_not_allowed);
    CHECK(response.body().empty());
}
