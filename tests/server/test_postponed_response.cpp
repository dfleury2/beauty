#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>

#include <chrono>
#include <string>
#include <thread>

namespace asio = boost::asio;

// --------------------------------------------------------------------------
// response::done() can be called from any user thread: the write must be
// handed over to the session strand, not started on the socket by the caller.
//
// The io_context is only run by hand here. While it is not running, the strand
// cannot execute anything: any byte received by the client was sent outside it.
// --------------------------------------------------------------------------
TEST_CASE("Postponed response is written from the session strand")
{
    using clock = std::chrono::steady_clock;

    constexpr auto timeout = std::chrono::seconds(2);
    constexpr auto poll_period = std::chrono::milliseconds(10);
    constexpr auto silence_duration = std::chrono::milliseconds(200);

    asio::io_context server_ioc;
    beauty::application app(server_ioc);
    beauty::server server(app);

    // The route postpones its response, the test completes it later
    beauty::response* postponed_response = nullptr;
    server.add_route("/postponed")
        .get([&postponed_response](const beauty::request&, beauty::response& res) {
            res.body() = "postponed";
            res.postpone();
            postponed_response = &res;
        });
    server.listen(0, "127.0.0.1");

    // Send the request
    const std::string request = "GET /postponed HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    const asio::ip::tcp::endpoint server_endpoint(
        asio::ip::make_address("127.0.0.1"), server.endpoint().port());

    asio::io_context client_ioc;
    asio::ip::tcp::socket client(client_ioc);
    client.connect(server_endpoint);
    asio::write(client, asio::buffer(request));

    // Run the server until the route is called. run_one() returns once the whole
    // read handler is finished, so the session has also registered its on_done()
    const auto request_deadline = clock::now() + timeout;
    while (!postponed_response && clock::now() < request_deadline) {
        server_ioc.run_one_for(poll_period);
    }
    REQUIRE(postponed_response);

    // Complete the response while nobody runs the strand: nothing must be sent
    postponed_response->done();
    std::this_thread::sleep_for(silence_duration);
    CHECK_MESSAGE(client.available() == 0,
        "done() wrote on the socket from the calling thread, outside the session strand");

    // Once the server runs again, the response must reach the client
    const auto response_deadline = clock::now() + timeout;
    while (client.available() == 0 && clock::now() < response_deadline) {
        server_ioc.run_one_for(poll_period);
    }
    CHECK_GT(client.available(), 0);
}
