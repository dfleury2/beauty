#include <doctest/doctest.h>

#include <beauty/server.hpp>
#include <beauty/client.hpp>

#include <chrono>
#include <cstddef>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// --------------------------------------------------------------------------
constexpr size_t operator"" _O(unsigned long long int s) { return s; }
constexpr size_t operator"" _Ko(unsigned long long int s) { return s * 1024; }
constexpr size_t operator"" _Mo(unsigned long long int s) { return s * 1024 * 1024; }

// --------------------------------------------------------------------------
std::vector sizes{ 16_O,
    1_Ko, 8_Ko, 512_Ko,
    1_Mo, 8_Mo, 16_Mo, 32_Mo,
//    128_Mo, 256_Mo, 512_Mo
};

// --------------------------------------------------------------------------
struct BigRequestResponseFixture
{
    BigRequestResponseFixture()
    {
        server.concurrency(2);  // 2 threads are needed here because of synchronous get
        server.body_limit(sizes.back());
        server.post("/query", [](const beauty::request& req, beauty::response& res) {
            auto size = req.a("size").as_integer();

            res.set(beauty::content_type::text_plain);

            if (size == 0) {
                res.body() = "POST VERB - REQUEST BODY SIZE=" + std::to_string(req.body().size());
            } else {
                res.body() = std::string(size, '0');
            }
        });

        server.listen();
        ep = server.endpoint();
    }

    ~BigRequestResponseFixture() {
        server.stop();
    }

    beauty::server server;
    beauty::endpoint ep;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BigRequestResponseFixture, "Simple post")
{
    std::string url = "http://127.0.0.1:" + std::to_string(ep.port()) + "/query";

    auto[ec, response] = beauty::client().post(url, "THIS IS THE POST REQUEST BODY");

    CHECK_EQ(ec, boost::system::errc::success);
    CHECK_EQ(response.body(), "POST VERB - REQUEST BODY SIZE=29");
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BigRequestResponseFixture, "Long request")
{
    std::string url = "http://127.0.0.1:" + std::to_string(ep.port()) + "/query";

    for(size_t s : sizes) {
        auto[ec, response] = beauty::client().post(url, std::string(s, '!'));

        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "POST VERB - REQUEST BODY SIZE=" + std::to_string(s));
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BigRequestResponseFixture, "Long response")
{
    std::string url = "http://127.0.0.1:" + std::to_string(ep.port()) + "/query";


    beauty::client client;
    client.body_limit(sizes.back());

    for(size_t s : sizes) {
        auto[ec, response] = client.post(url + "?size=" + std::to_string(s), "");

        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body().size(), s);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BigRequestResponseFixture, "Long request and response")
{
    std::string url = "http://127.0.0.1:" + std::to_string(ep.port()) + "/query";

    beauty::client client;
    client.body_limit(sizes.back());

    for(size_t s : sizes) {
        auto[ec, response] = client.post(
                url + "?size=" + std::to_string(s),
                std::string(s, '!'));

        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body().size(), s);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(BigRequestResponseFixture, "Too large responses are refused")
{
    const std::string url = "http://127.0.0.1:" + std::to_string(ep.port()) + "/query?size=";

    beauty::client client;
    std::size_t limit = 25_Mo; // By default

    SUBCASE("Default limit") {}

    SUBCASE("Limit of the client") {
        limit = 1_Ko;
        client.body_limit(limit);
    }

    SUBCASE("Synchronous") {
        const auto [accepted_ec, accepted] = client.post(url + std::to_string(limit));
        CHECK_FALSE(accepted_ec);
        CHECK_EQ(accepted.body().size(), limit);

        const auto [refused_ec, refused] = client.post(url + std::to_string(limit + 1));
        CHECK_EQ(refused_ec, beast::http::error::body_limit);
        CHECK(refused.body().empty());
    }

    SUBCASE("Asynchronous") {
        constexpr auto timeout = std::chrono::seconds(10);

        const auto post = [&](std::size_t size) {
            auto result = std::make_shared<std::promise<beauty::client::client_response>>();
            client.post(url + std::to_string(size),
                [result](boost::system::error_code ec, beauty::response&& response) {
                    result->set_value({ec, std::move(response)});
                });

            auto received = result->get_future();
            REQUIRE_EQ(received.wait_for(timeout), std::future_status::ready);

            return received.get();
        };

        CHECK_EQ(post(limit + 1).first, beast::http::error::body_limit);

        // The client can still be used, without the end of the refused response
        const auto [accepted_ec, accepted] = post(limit);
        CHECK_FALSE(accepted_ec);
        CHECK_EQ(accepted.body().size(), limit);
    }
}
