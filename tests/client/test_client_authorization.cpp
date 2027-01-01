#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>

#include <boost/asio.hpp>
#include <boost/beast/http.hpp>

#include <chrono>
#include <string>
#include <utility>

namespace asio = boost::asio;

// --------------------------------------------------------------------------
// Server reading the headers of one request, then closing the connection
// --------------------------------------------------------------------------
struct ClientAuthorizationFixture
{
    std::string url(const std::string& scheme, const std::string& user_info) const
    {
        return scheme + "://" + user_info + "127.0.0.1:"
            + std::to_string(acceptor.local_endpoint().port()) + "/";
    }

    std::string read_headers()
    {
        auto connection = acceptor.accept();
        std::string headers;
        asio::read_until(connection, asio::dynamic_buffer(headers), "\r\n\r\n");

        return headers;
    }

    asio::io_context ioc;
    asio::ip::tcp::acceptor acceptor{ioc, {asio::ip::make_address("127.0.0.1"), 0}};
    beauty::application app;
    beauty::client client{app};
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientAuthorizationFixture, "HTTP client - login and password of the URL")
{
    SUBCASE("With a login") {
        client.get(url("http", "login:password@"), [](boost::system::error_code, beauty::response&&) {});

        // "login:password" in base64
        const auto headers = read_headers();
        INFO("Headers: ", headers);
        CHECK_NE(headers.find("\r\nAuthorization: Basic bG9naW46cGFzc3dvcmQ=\r\n"), std::string::npos);
    }

    SUBCASE("Already set on the request") {
        constexpr auto no_timeout = std::chrono::seconds(0);
        beauty::request request;
        request.method(boost::beast::http::verb::get);
        request.set(boost::beast::http::field::authorization, "Bearer token");
        client.send_request(std::move(request), no_timeout, url("http", "login:password@"),
            [](boost::system::error_code, beauty::response&&) {});

        const auto headers = read_headers();
        INFO("Headers: ", headers);
        CHECK_NE(headers.find("\r\nAuthorization: Bearer token\r\n"), std::string::npos);
        CHECK_EQ(headers.find("Basic"), std::string::npos);
    }

    SUBCASE("Without login") {
        client.get(url("http", ""), [](boost::system::error_code, beauty::response&&) {});

        CHECK_EQ(read_headers().find("Authorization"), std::string::npos);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientAuthorizationFixture, "Websocket client - login and password of the URL")
{
    SUBCASE("With a login") {
        client.ws(url("ws", "login:password@"), beauty::ws_handler());

        const auto headers = read_headers();
        INFO("Headers: ", headers);
        CHECK_NE(headers.find("\r\nAuthorization: Basic bG9naW46cGFzc3dvcmQ=\r\n"), std::string::npos);
    }

    SUBCASE("Without login") {
        client.ws(url("ws", ""), beauty::ws_handler());

        CHECK_EQ(read_headers().find("Authorization"), std::string::npos);
    }
}
