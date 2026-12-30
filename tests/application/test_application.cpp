#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/timer.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>

// --------------------------------------------------------------------------
TEST_CASE("Run and stop")
{
    beauty::application app;

    CHECK_FALSE(app.is_started());

    app.start();

    CHECK(app.is_started());

    app.stop();

    CHECK_FALSE(app.is_started());
}

// --------------------------------------------------------------------------
TEST_CASE("Run Twice")
{
    beauty::start();
    CHECK(beauty::is_started());

    bool timer_is_called = false;
    beauty::after(0.100, [&] {timer_is_called = true;});
    beauty::after(0.150, [&] {timer_is_called = false;});

    beauty::start();

    // The first timer is called
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    CHECK(timer_is_called);

    // The second timer must not be called
    beauty::stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));

    CHECK(timer_is_called);
}

// --------------------------------------------------------------------------
TEST_CASE("Asynchronous post")
{
    beauty::application app;
    app.start();

    int was_called = 0;
    auto f = [&was_called]() { ++was_called; };

    app.post(f);

    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    app.stop();

    CHECK_EQ(was_called, 1);
}

// --------------------------------------------------------------------------
TEST_CASE("External context")
{
    boost::asio::io_context ioc;
    std::thread ioc_runner;
    int was_called = 0;

    {
        beauty::application app(ioc);

        ioc_runner = std::thread([&ioc] { ioc.run(); });

        app.start();

        auto f = [&was_called]() { ++was_called; };

        app.post(f);

        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        app.stop();
    }

    // The application releases its work guard: ioc.run() returns, before ioc is destroyed
    ioc_runner.join();

    CHECK_EQ(was_called, 1);
}

// --------------------------------------------------------------------------
// stop() waits for the worker threads: a handler is run by one of them, so it
// must not wait for itself
// --------------------------------------------------------------------------
TEST_CASE("Stop called from a handler")
{
    constexpr auto timeout = std::chrono::seconds(2);

    std::promise<void> stop_returned;
    auto is_stop_returned = stop_returned.get_future();
    beauty::application app; // Destroyed first, its handlers use the objects above

    SUBCASE("One worker") {
        app.start();
        app.post([&] {
            app.stop();
            stop_returned.set_value();
        });
        CHECK(is_stop_returned.wait_for(timeout) == std::future_status::ready);
    }

    SUBCASE("All the workers at the same time") {
        constexpr int worker_count = 2;

        // Each handler waits for the other one, so they run on different workers
        std::atomic_int ready_count = 0;
        std::atomic_int stopped_count = 0;
        const auto stop_together = [&] {
            ++ready_count;
            while (ready_count < worker_count) {
                std::this_thread::yield();
            }

            app.stop();
            if (++stopped_count == worker_count) {
                stop_returned.set_value();
            }
        };

        app.start(worker_count);
        for (int worker = 0; worker < worker_count; ++worker) {
            app.post(stop_together);
        }
        CHECK(is_stop_returned.wait_for(timeout) == std::future_status::ready);
    }

    SUBCASE("The application can be started again") {
        app.start();
        app.post([&] { app.stop(); });
        app.wait();

        app.start();
        app.post([&] { stop_returned.set_value(); });
        CHECK(is_stop_returned.wait_for(timeout) == std::future_status::ready);
    }
}

// --------------------------------------------------------------------------
// The handler may use objects destroyed after wait() or stop()
// --------------------------------------------------------------------------
TEST_CASE("The handler calling stop is finished before the application ends")
{
    constexpr auto handler_duration = std::chrono::milliseconds(100);

    std::promise<void> stop_returned;
    std::atomic_bool is_handler_finished = false;
    beauty::application app; // Destroyed first, its handlers use the objects above

    app.start();
    app.post([&] {
        app.stop();
        stop_returned.set_value();
        std::this_thread::sleep_for(handler_duration);
        is_handler_finished = true;
    });

    SUBCASE("wait") {
        app.wait();
    }

    SUBCASE("stop") {
        stop_returned.get_future().wait_for(std::chrono::seconds(2));
        app.stop();
    }

    CHECK(is_handler_finished);
}

// --------------------------------------------------------------------------
// The handlers (post, timers, WebSockets...) can throw any type
// --------------------------------------------------------------------------
TEST_CASE("The workers survive to the exceptions of the handlers")
{
    beauty::application app;
    std::promise<void> next_handler;

    app.start();
    app.post([] { throw std::runtime_error("Standard exception"); });
    app.post([] { throw 42; });
    app.post([&next_handler] { next_handler.set_value(); });

    CHECK_EQ(next_handler.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
}
