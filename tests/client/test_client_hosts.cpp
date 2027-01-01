#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// --------------------------------------------------------------------------
// Two servers and only one client: a request must never be sent on the
// connection opened for another server
// --------------------------------------------------------------------------
struct TwoServersFixture
{
    TwoServersFixture()
    {
        first_server.add_route("/").get([](const beauty::request&, beauty::response& res) {
            res.body() = "first";
        });
        first_server.listen(0, "127.0.0.1");

        second_server.add_route("/").get([](const beauty::request&, beauty::response& res) {
            res.body() = "second";
        });
        second_server.listen(0, "127.0.0.1");
    }

    // Asynchronous request, the future holds the response body
    std::future<std::string> get(const beauty::server& server)
    {
        auto body = std::make_shared<std::promise<std::string>>();
        client.get("http://127.0.0.1:" + std::to_string(server.port()) + "/",
            [body](boost::system::error_code ec, beauty::response&& response) {
                body->set_value(ec ? ec.message() : response.body());
            });

        return body->get_future();
    }

    static std::string wait(std::future<std::string> body)
    {
        constexpr auto timeout = std::chrono::seconds(10);
        if (body.wait_for(timeout) != std::future_status::ready) {
            return "timeout";
        }

        return body.get();
    }

    beauty::application first_app;
    beauty::server first_server{first_app};
    beauty::application second_app;
    beauty::server second_server{second_app};

    beauty::application client_app;
    beauty::client client{client_app};
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TwoServersFixture, "Asynchronous requests to several hosts")
{
    SUBCASE("One after the other") {
        CHECK_EQ(wait(get(first_server)), "first");
        CHECK_EQ(wait(get(second_server)), "second");
        CHECK_EQ(wait(get(first_server)), "first");
    }

    SUBCASE("All at once") {
        auto first_body = get(first_server);
        auto second_body = get(second_server);
        auto last_body = get(first_server);

        CHECK_EQ(wait(std::move(first_body)), "first");
        CHECK_EQ(wait(std::move(second_body)), "second");
        CHECK_EQ(wait(std::move(last_body)), "first");
    }
}

// --------------------------------------------------------------------------
// As when a callback sends a request while the main thread sends another one
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(TwoServersFixture, "Asynchronous requests sent by several threads")
{
    constexpr int request_count = 500;

    // False if a response comes from the other server, or is missing
    const auto check_responses = [this](const beauty::server& server, const std::string& expected_body) {
        std::vector<std::future<std::string>> bodies;
        for (int request = 0; request < request_count; ++request) {
            bodies.push_back(get(server));
        }

        return std::all_of(bodies.begin(), bodies.end(),
            [&expected_body](auto& body) { return wait(std::move(body)) == expected_body; });
    };

    auto first_checked = std::async(std::launch::async,
        [&] { return check_responses(first_server, "first"); });
    auto second_checked = std::async(std::launch::async,
        [&] { return check_responses(second_server, "second"); });

    CHECK(first_checked.get());
    CHECK(second_checked.get());
}

// --------------------------------------------------------------------------
// A server with several virtual hosts needs the port to choose the right one
// --------------------------------------------------------------------------
TEST_CASE("The Host header contains the port of the url")
{
    beauty::application server_app;
    beauty::server server(server_app);
    server.add_route("/").get([](const beauty::request& req, beauty::response& res) {
        res.body() = std::string(req[beauty::http::field::host]);
    });
    server.listen(0, "127.0.0.1");
    const auto host = "127.0.0.1:" + std::to_string(server.port());

    const auto [ec, response] = beauty::client().get("http://" + host + "/");

    CHECK_FALSE(ec);
    CHECK_EQ(response.body(), host);
}
