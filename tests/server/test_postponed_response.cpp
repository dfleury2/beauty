#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>

#include <atomic>
#include <chrono>
#include <stdexcept>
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
    // read handler is finished, so the session has also kept the response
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

// --------------------------------------------------------------------------
struct PostponedFixture
{
    // Send two requests on the same connection, and read until the server closes it
    std::string get_twice(const std::string& path)
    {
        constexpr auto timeout = std::chrono::seconds(2);

        server.listen(0, "127.0.0.1");
        asio::io_context client_ioc;
        asio::ip::tcp::socket client(client_ioc);
        client.connect(asio::ip::tcp::endpoint(
            asio::ip::make_address("127.0.0.1"), server.endpoint().port()));

        const std::string request = "GET " + path + " HTTP/1.1\r\nHost: beauty\r\n";
        asio::write(client, asio::buffer(request + "\r\n"));
        asio::write(client, asio::buffer(request + "Connection: close\r\n\r\n"));

        std::string received;
        asio::async_read(client, asio::dynamic_buffer(received),
            [](boost::system::error_code, std::size_t) {});
        client_ioc.run_for(timeout);

        // Never leave a pending read on the local variables
        client.close();
        client_ioc.restart();
        client_ioc.run();

        return received;
    }

    static int count(const std::string& received, const std::string& text)
    {
        int found_count = 0;
        for (auto found = received.find(text); found != std::string::npos;
                found = received.find(text, found + text.size())) {
            ++found_count;
        }

        return found_count;
    }

    beauty::application app;
    beauty::server server{app};
};

// --------------------------------------------------------------------------
// The response may be ready before the end of the route
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(PostponedFixture, "Postponed response completed before the end of the route")
{
    SUBCASE("By the route itself") {
        server.add_route("/").get([](const beauty::request&, beauty::response& response) {
            response.postpone();
            response.body() = "completed";
            response.done();
        });
    }

    SUBCASE("By another thread") {
        server.add_route("/").get([](const beauty::request&, beauty::response& response) {
            response.postpone();
            std::thread([&response] {
                response.body() = "completed";
                response.done();
            }).join();
        });
    }

    const auto received = get_twice("/");

    CHECK_EQ(count(received, "HTTP/1.1 200"), 2);
    CHECK_EQ(count(received, "completed"), 2);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(PostponedFixture, "A response is sent only once")
{
    SUBCASE("Completed but not postponed") {
        server.add_route("/").get([](const beauty::request&, beauty::response& response) {
            response.done();
        });
        CHECK_EQ(count(get_twice("/"), "HTTP/1.1 200"), 2);
    }

    SUBCASE("Completed twice") {
        server.add_route("/").get([](const beauty::request&, beauty::response& response) {
            response.postpone();
            response.done();
            response.done();
        });
        CHECK_EQ(count(get_twice("/"), "HTTP/1.1 200"), 2);
    }

    SUBCASE("Completed before an exception") {
        server.add_route("/").get([](const beauty::request&, beauty::response& response) {
            response.postpone();
            response.done();
            throw std::runtime_error("Too late");
        });
        const auto received = get_twice("/");
        CHECK_EQ(count(received, "HTTP/1.1 500"), 2);
        CHECK_EQ(count(received, "HTTP/1.1"), 2);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(PostponedFixture, "A route may use on_done() without preventing its response")
{
    std::atomic<int> done_count{0};
    server.add_route("/").get([&done_count](const beauty::request&, beauty::response& response) {
        response.postpone();
        response.on_done([&done_count] { ++done_count; });
        response.done();
    });

    CHECK_EQ(count(get_twice("/"), "HTTP/1.1 200"), 2);
    CHECK_EQ(done_count.load(), 2);
}
