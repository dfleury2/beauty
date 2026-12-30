#include <doctest/doctest.h>

#include <beauty/acceptor.hpp>
#include <beauty/application.hpp>
#include <beauty/client.hpp>

#include <boost/asio.hpp>

#include <chrono>
#include <memory>
#include <string>

namespace asio = boost::asio;

// --------------------------------------------------------------------------
// Too many open files is an usual accept error under a peak of connections: it
// must not stop the server. A real one depends on the limits of the system,
// so the error is given directly to the accept handler.
// --------------------------------------------------------------------------
TEST_CASE("Server still accepts connections after an accept error")
{
    constexpr auto request_timeout = std::chrono::seconds(2);

    beauty::application app;
    beauty::router router;
    router.add_route(beast::http::verb::get, beauty::route("/",
        [](const beauty::request&, beauty::response& res) { res.body() = "alive"; }));

    app.start();
    beauty::endpoint endpoint(asio::ip::make_address("127.0.0.1"), 0);
    auto acceptor = std::make_shared<beauty::acceptor>(app, endpoint, router);

    // The first accept fails
    acceptor->on_accept(asio::error::no_descriptors);
    CHECK(app.is_started());

    // The next one must serve the client
    const std::string url = "http://127.0.0.1:" + std::to_string(endpoint.port()) + "/";
    const auto [ec, response] = beauty::client().get_before(request_timeout, url);
    CHECK_FALSE(ec);
    CHECK_EQ(response.body(), "alive");

    acceptor->stop();
    app.stop();
}

// --------------------------------------------------------------------------
TEST_CASE("Acceptor stopped after an accept error does not accept again")
{
    constexpr auto retry_duration = std::chrono::milliseconds(300);

    asio::io_context ioc;
    beauty::application app(ioc);
    beauty::router router;
    beauty::endpoint endpoint(asio::ip::make_address("127.0.0.1"), 0);
    auto acceptor = std::make_shared<beauty::acceptor>(app, endpoint, router);
    const std::weak_ptr<beauty::acceptor> acceptor_alive = acceptor;

    acceptor->on_accept(asio::error::no_descriptors);
    acceptor->stop();
    acceptor.reset();
    ioc.run_for(retry_duration);

    // A pending accept or retry would keep it alive
    CHECK(acceptor_alive.expired());
}
