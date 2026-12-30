#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <chrono>
#include <string>
#include <utility>

namespace asio = boost::asio;
namespace beast = boost::beast;

// --------------------------------------------------------------------------
// A response to HEAD has no body: the client would take it for the next response
// --------------------------------------------------------------------------
TEST_CASE("The connection can be used after a HEAD request")
{
    beauty::application app;
    beauty::server server(app);
    server.add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "alive";
    });
    server.add_route("/upload").post([](const beauty::request&, beauty::response&) {});
    server.listen(0, "127.0.0.1");

    std::string path;
    auto expected_status = beast::http::status::unknown;
    SUBCASE("Route found") {
        path = "/";
        expected_status = beast::http::status::ok;
    }
    SUBCASE("Method not allowed") {
        path = "/upload";
        expected_status = beast::http::status::method_not_allowed;
    }
    SUBCASE("Not found") {
        path = "/unknown";
        expected_status = beast::http::status::not_found;
    }

    asio::io_context client_ioc;
    asio::ip::tcp::socket client(client_ioc);
    client.connect({asio::ip::make_address("127.0.0.1"),
        static_cast<asio::ip::port_type>(server.port())});
    const std::string requests = "HEAD " + path + " HTTP/1.1\r\nHost: a\r\n\r\n"
        "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n";
    asio::write(client, asio::buffer(requests));

    beast::flat_buffer buffer;
    boost::system::error_code ec;
    beast::http::response_parser<beast::http::string_body> head_response;
    head_response.skip(true);
    beast::http::read(client, buffer, head_response, ec);
    CHECK_FALSE(ec);
    CHECK_EQ(head_response.get().result(), expected_status);

    beast::http::response<beast::http::string_body> get_response;
    beast::http::read(client, buffer, get_response, ec);
    CHECK_FALSE(ec);
    CHECK_EQ(get_response.body(), "alive");
}

// --------------------------------------------------------------------------
// Same header as for a GET request, with the settings of the GET route
// --------------------------------------------------------------------------
TEST_CASE("HEAD request on a GET route")
{
    beauty::application app;
    beauty::server server(app);
    server.add_route("/person/:id").get([](const beauty::request& request, beauty::response& response) {
        response.set(beauty::content_type::application_json);
        response.body() = request.a("id").as_string();
        response.postpone();
        response.done();
    });
    server.listen(0, "127.0.0.1");

    beauty::request request;
    request.method(beast::http::verb::head);
    const auto [ec, response] = beauty::client().send_request(std::move(request), std::chrono::seconds(2),
        "http://127.0.0.1:" + std::to_string(server.port()) + "/person/12345");

    CHECK_FALSE(ec);
    CHECK_EQ(response.result(), beast::http::status::ok);
    CHECK_EQ(std::string(response[beast::http::field::content_type]), "application/json");
    CHECK_EQ(std::string(response[beast::http::field::content_length]), "5");
    CHECK(response.body().empty());
}
