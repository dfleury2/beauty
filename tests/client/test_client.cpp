#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/server.hpp>
#include <beauty/client.hpp>

#include <atomic>
#include <chrono>
#include <thread>

#include "wait_until.hpp"

using namespace std::chrono_literals;

namespace {
bool call = false;
}

// --------------------------------------------------------------------------
struct ClientFixture
{
    ClientFixture()
    {
        server.concurrency(2); // 2 threads are needed here because of synchronous get
        server.get("/index.html", [](const beauty::request& req, beauty::response& res) {
            auto delay = req.a("delay").as_double();
            auto filename = req.a("filename").as_string();

            res.set(beauty::content_type::text_plain);
            res.body() = "GET VERB";
            if (!filename.empty()) res.body() += ":" + filename;
            call = true;

            if (delay != 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds((int)(delay * 1000)));
            }
        });

        server.del("/index.html", [](const beauty::request& req, beauty::response& res) {
            auto delay = req.a("delay").as_double();

            res.set(beauty::content_type::text_plain);
            res.body() = "DELETE VERB";
            call = true;

            if (delay != 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds((int)(delay * 1000)));
            }
        });

        server.post("/index.html", [](const beauty::request& req, beauty::response& res) {
            auto delay = req.a("delay").as_double();
            auto with_body = req.a("with_body");

            res.set(beauty::content_type::text_plain);
            res.body() = "POST VERB - BODY SIZE=" + std::to_string(req.body().size());
            if (with_body == "true") res.body() += ":" + req.body();
            call = true;

            if (delay != 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds((int)(delay * 1000)));
            }
        });

        server.put("/index.html", [](const beauty::request& req, beauty::response& res) {
            auto delay = req.a("delay").as_double();

            res.set(beauty::content_type::text_plain);
            res.body() = "PUT VERB - BODY SIZE=" + std::to_string(req.body().size());
            call = true;

            if (delay != 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds((int)(delay * 1000)));
            }
        });
        server.listen();
        port = server.port();
    }

    ~ClientFixture() {
        server.stop();
    }

    beauty::server server;
    int port;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Get Synchronous")
{
    call = false;
    auto[ec, response] = beauty::client().get("http://127.0.0.1:" + std::to_string(port) + "/index.html");

    CHECK_EQ(ec, boost::system::errc::success);
    CHECK_EQ(response.body(), "GET VERB");
    CHECK(call);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Get Synchronous with escape/unescape")
{
    SUBCASE("No escape") {
        auto[ec, response] = beauty::client().get("http://127.0.0.1:" + std::to_string(port) + "/index.html?filename=/tmp/srv/data.pcapng");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "GET VERB:/tmp/srv/data.pcapng");
    }

    SUBCASE("No escape") {
        auto[ec, response] = beauty::client().get("http://127.0.0.1:" + std::to_string(port) + "/index.html?filename=%2ftmp%2fsrv%2fdata%2Epcapng");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "GET VERB:/tmp/srv/data.pcapng");
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Get Asynchronous")
{
    std::atomic<bool> called = false;

    auto cb = [&called](boost::system::error_code ec, beauty::response&& response) {
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "GET VERB");
        called = true;
    };

    beauty::client().get("http://127.0.0.1:" + std::to_string(port) + "/index.html", cb);

    CHECK(beauty::test::wait_until([&] { return called.load(); }));
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Get Synchronous Timeout ")
{
    beauty::client client;
    SUBCASE("No timeout") {
        auto[ec, response] = client.get_before(10s, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=0.250");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "GET VERB");
    }

    SUBCASE("Timeout") {
        auto[ec, response] = client.get_before(250ms, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=1.000");
        CHECK_EQ(ec.value(), boost::system::errc::timed_out);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Get Asynchronous Timeout ")
{
    std::atomic<bool> called = false;

    beauty::client client;

    SUBCASE("Get No timeout") {
        called = false;

        auto cb = [&called](boost::system::error_code ec, beauty::response&& response) {
            CHECK_EQ(ec, boost::system::errc::success);
            CHECK_EQ(response.body(), "GET VERB");
            called = true;
        };

        client.get_before(10s, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=0.252", cb);

        CHECK(beauty::test::wait_until([&] { return called.load(); }));
    }


    SUBCASE("Get Timeout") {
        std::atomic<int> call_count = 0;

        auto cb = [&call_count](boost::system::error_code ec, beauty::response&& response) {
            CHECK_EQ(ec.value(), boost::system::errc::timed_out);
            CHECK_EQ(response.body().size(), 0);
            ++call_count;
        };

        client.get_before(300ms, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=1.000", std::move(cb));

        CHECK(beauty::test::wait_until([&] { return call_count >= 1; }));

        // Not called again by the late response of the server
        std::this_thread::sleep_for(1s);
        CHECK_EQ(call_count.load(), 1);
    }
}

// --------------------------------------------------------------------------
// Issue #67: with several I/O threads, the timeout path (on_timer -> fail) and the response
// path (on_read) can both run the callback of the same request at the same time.
// The timeout callback is made slow on purpose, so the response arrives while it is running.
TEST_CASE("Get Asynchronous Timeout callback called only once with several threads")
{
    constexpr int application_threads = 4;
    constexpr auto timeout = 50ms;
    constexpr auto server_delay = 100ms;
    constexpr auto timeout_callback_duration = 300ms;
    constexpr auto wait_all_completions = 600ms;

    // Dedicated application, so the timer and the response can complete on distinct threads
    beauty::application app;
    beauty::server server(app);
    server.concurrency(application_threads);

    // Route answering after the client timeout, but before the timeout callback returns
    server.get("/slow", [server_delay](const beauty::request& req, beauty::response& res) {
        std::this_thread::sleep_for(server_delay);
        res.set(beauty::content_type::text_plain);
        res.body() = "SLOW";
    });
    server.listen();
    const int port = server.port();

    std::atomic<int> callback_calls{0};
    std::atomic<int> callbacks_running{0};
    std::atomic<bool> concurrent_calls{false};

    // Count the completions and detect two of them running at the same time
    auto callback = [&, timeout_callback_duration](boost::system::error_code ec,
                                                   beauty::response&& response) {
        ++callback_calls;
        if (++callbacks_running > 1) {
            concurrent_calls = true;
        }

        if (ec) {
            std::this_thread::sleep_for(timeout_callback_duration);
        }

        --callbacks_running;
    };

    beauty::client client(app);
    client.get_before(timeout, "http://127.0.0.1:" + std::to_string(port) + "/slow", callback);

    CHECK(beauty::test::wait_until([&] { return callback_calls >= 1; }));
    std::this_thread::sleep_for(wait_all_completions);

    CHECK_FALSE(concurrent_calls.load());
    CHECK_EQ(callback_calls.load(), 1);

    server.stop();
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Delete Synchronous")
{
    call = false;
    auto[ec, response] = beauty::client().del("http://127.0.0.1:" + std::to_string(port) + "/index.html");

    CHECK_EQ(ec, boost::system::errc::success);
    CHECK_EQ(response.body(), "DELETE VERB");
    CHECK(call);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Post Synchronous")
{
    call = false;
    auto[ec, response] = beauty::client().post("http://127.0.0.1:" + std::to_string(port) + "/index.html", "I am the request body");

    CHECK_EQ(ec, boost::system::errc::success);
    CHECK_EQ(response.body(), "POST VERB - BODY SIZE=21");
    CHECK(call);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Post Synchronous with escape/unescape")
{
    SUBCASE("No escape") {
        auto[ec, response] = beauty::client().post("http://127.0.0.1:" + std::to_string(port) + "/index.html?with_body=true",
                                                   "I am the request body");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "POST VERB - BODY SIZE=21:I am the request body");
    }

    SUBCASE("No escape with special char") {
        auto[ec, response] = beauty::client().post("http://127.0.0.1:" + std::to_string(port) + "/index.html?with_body=true",
                                                   "I%20am%20the%20request%20body");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "POST VERB - BODY SIZE=29:I%20am%20the%20request%20body");
    }

    SUBCASE("No escape with special char") {
        auto[ec, response] = beauty::client().post("http://127.0.0.1:" + std::to_string(port) + "/index.html?with_body=true",
                                                   beauty::escape("I am the request body"));
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "POST VERB - BODY SIZE=29:I%20am%20the%20request%20body");
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Post synchronous Timeout ")
{
    beauty::client client;
    SUBCASE("No timeout") {
        auto[ec, response] = client.post_before(10.0, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=0.250", "I am the POST request body");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "POST VERB - BODY SIZE=26");
    }

    SUBCASE("Timeout") {
        auto[ec, response] = client.post_before(250ms, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=1.000", "I am the POST request body");
        CHECK_EQ(ec.value(), boost::system::errc::timed_out);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Put Synchronous")
{
    call = false;
    auto[ec, response] = beauty::client().put("http://127.0.0.1:" + std::to_string(port) + "/index.html", "I am the PUT request body");

    CHECK_EQ(ec, boost::system::errc::success);
    CHECK_EQ(response.body(), "PUT VERB - BODY SIZE=25");
    CHECK(call);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Put synchronous Timeout ")
{
    beauty::client client;
    SUBCASE("No timeout") {
        auto[ec, response] = client.put_before(10.0, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=0.250", "I am the PUT request body");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "PUT VERB - BODY SIZE=25");
    }

    SUBCASE("Timeout") {
        auto[ec, response] = client.put_before(0.250, "http://127.0.0.1:" + std::to_string(port) + "/index.html?delay=1.000", "I am the PUT request body");
        CHECK_EQ(ec.value(), boost::system::errc::timed_out);
    }
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientFixture, "Get Asynchronous connection failure with tiemout")
{
    std::atomic<int> number_if_calls = 0;

    auto cb = [&number_if_calls](boost::system::error_code ec, beauty::response&& response) {
        ++number_if_calls;
    };

    beauty::client().get_before(0.250, "http://127.0.0.1:65439/index.html", cb);

    CHECK(beauty::test::wait_until([&] { return number_if_calls >= 1; }));

    // Not called again
    std::this_thread::sleep_for(500ms);
    CHECK_EQ(number_if_calls.load(), 1);
}

// --------------------------------------------------------------------------
TEST_CASE("Distinct app for two servers")
{
    beauty::application app;
    beauty::server subserver(app);
    subserver.get("/subquery", [](const beauty::request& req, beauty::response& res) {
        res.body() = "OK";
    });
    subserver.listen();
    int sub_port = subserver.port();

    beauty::server server;
    server.get("/query", [sub_port](const beauty::request& req, beauty::response& res) {
        res.body() = "OK";

        // This synchronous client will lock the io context for the subquery if no distinct app is used
        beauty::client client;
        auto [ec, response] = client.get("http://127.0.0.1:" + std::to_string(sub_port) + "/subquery");
        CHECK_EQ(ec, boost::system::errc::success);
        CHECK_EQ(response.body(), "OK");
    });
    server.listen();
    int port = server.port();

    beauty::client client;
    auto [ec, response] = client.get("http://127.0.0.1:" + std::to_string(port) + "/query");
    CHECK_EQ(ec, boost::system::errc::success);
    CHECK_EQ(response.body(), "OK");
}
