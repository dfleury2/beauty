#include <doctest/doctest.h>

#include <beauty/server.hpp>
#include <beauty/client.hpp>

#include <chrono>
#include <future>
#include <string>

// -----------------------------------------------------------------------------
TEST_CASE("Slow and Fast queries")
{
    constexpr auto timeout = std::chrono::seconds(10);

    // The slow request lasts until the end of the fast one: no duration to measure, it would
    // depend on the load of the machine
    std::promise<void> slow_started;
    std::promise<void> fast_done;
    auto slow_end = fast_done.get_future();

    // Two threads: a slow request must not block the other ones
    beauty::server server;
    server.add_route("/slow-response").get([&](const auto&, auto&) {
        slow_started.set_value();
        slow_end.wait_for(timeout);
    });
    server.add_route("/fast-response").get([](const auto&, auto&) {});
    server.concurrency(2);
    server.listen(0, "127.0.0.1");
    const auto url = "http://127.0.0.1:" + std::to_string(server.port());

    // The fast request is sent while the slow one is running
    std::promise<boost::system::error_code> slow_result;
    auto slow_response = slow_result.get_future();
    beauty::client slow_client;
    slow_client.get(url + "/slow-response", [&](boost::system::error_code ec, beauty::response&&) {
        slow_result.set_value(ec);
    });
    REQUIRE_EQ(slow_started.get_future().wait_for(timeout), std::future_status::ready);

    std::promise<boost::system::error_code> fast_result;
    auto fast_response = fast_result.get_future();
    beauty::client fast_client;
    fast_client.get(url + "/fast-response", [&](boost::system::error_code ec, beauty::response&&) {
        fast_result.set_value(ec);
    });

    // Answered before the end of the slow request
    const auto fast_status = fast_response.wait_for(timeout / 2);
    CHECK_EQ(fast_status, std::future_status::ready);
    CHECK_EQ(slow_response.wait_for(std::chrono::seconds(0)), std::future_status::timeout);
    fast_done.set_value();

    REQUIRE_EQ(fast_response.wait_for(timeout), std::future_status::ready);
    CHECK_FALSE(fast_response.get());
    REQUIRE_EQ(slow_response.wait_for(timeout), std::future_status::ready);
    CHECK_FALSE(slow_response.get());
}
