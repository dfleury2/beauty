#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/timer.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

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

    std::atomic_bool timer_is_called = false;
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

// --------------------------------------------------------------------------
// The clients, the timers and the servers start their application when needed,
// maybe from several threads at the same time: only one pool must be created
// --------------------------------------------------------------------------
TEST_CASE("Start called from several threads")
{
    using clock = std::chrono::steady_clock;

    constexpr int round_count = 500;
    constexpr int caller_count = 8;
    static constexpr int worker_count = 1;
    constexpr int handler_count = 2;
    constexpr auto handler_duration = std::chrono::milliseconds(1);

    int oversized_pool_count = 0;
    for (int round = 0; round < round_count; ++round) {
        std::atomic<int> running_handlers{0};
        std::atomic<int> remaining_handlers{handler_count};
        std::atomic<bool> is_oversized{false};
        beauty::application app;

        // All the callers start the application at the same time
        std::atomic<int> waiting_callers{caller_count};
        std::vector<std::thread> callers;
        for (int caller = 0; caller < caller_count; ++caller) {
            callers.emplace_back([&app, &waiting_callers] {
                --waiting_callers;
                while (waiting_callers != 0) {}
                app.start(worker_count);
            });
        }
        for (auto& caller : callers) {
            caller.join();
        }

        // A single worker never runs two handlers at the same time
        for (int handler = 0; handler < handler_count; ++handler) {
            app.post([&] {
                ++running_handlers;
                const auto deadline = clock::now() + handler_duration;
                while (clock::now() < deadline) {
                    if (running_handlers > worker_count) {
                        is_oversized = true;
                    }
                }
                --running_handlers;
                --remaining_handlers;
            });
        }
        while (remaining_handlers != 0) {
            std::this_thread::yield();
        }

        if (is_oversized) {
            ++oversized_pool_count;
        }
    }

    CHECK_EQ(oversized_pool_count, 0);
}

// --------------------------------------------------------------------------
TEST_CASE("Start and stop called from several threads")
{
    constexpr int caller_count = 4;
    static constexpr int call_count = 25;

    beauty::application app;
    std::vector<std::thread> callers;
    for (int caller = 0; caller < caller_count; ++caller) {
        callers.emplace_back([&app] {
            for (int call = 0; call < call_count; ++call) {
                app.start(2);
                app.stop();
            }
        });
    }
    for (auto& caller : callers) {
        caller.join();
    }
    CHECK(app.is_stopped());

    // The application still works
    std::promise<void> handler_called;
    app.start();
    app.post([&handler_called] { handler_called.set_value(); });
    CHECK_EQ(handler_called.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
}

// --------------------------------------------------------------------------
// The caller of start() waits for the previous workers: it must not block them
// --------------------------------------------------------------------------
TEST_CASE("Start called by a handler and by another thread after a stop")
{
    constexpr auto timeout = std::chrono::seconds(2);
    constexpr auto handler_duration = std::chrono::milliseconds(100);

    beauty::application app;
    std::promise<void> handler_running;
    std::promise<void> stopped;

    app.start(2);
    app.post([&] {
        handler_running.set_value();
        std::this_thread::sleep_for(handler_duration);
        app.start(2);
    });
    REQUIRE_EQ(handler_running.get_future().wait_for(timeout), std::future_status::ready);
    app.post([&] {
        app.stop();
        stopped.set_value();
    });
    REQUIRE_EQ(stopped.get_future().wait_for(timeout), std::future_status::ready);
    app.start(2);
    CHECK(app.is_started());

    std::promise<void> handler_called;
    app.post([&handler_called] { handler_called.set_value(); });
    CHECK_EQ(handler_called.get_future().wait_for(timeout), std::future_status::ready);
}

// --------------------------------------------------------------------------
// The objects of a worker thread are destroyed after its last handler: they may
// use objects which are destroyed after the application
// --------------------------------------------------------------------------
struct SlowThreadObject
{
    ~SlowThreadObject()
    {
        constexpr auto destruction_duration = std::chrono::milliseconds(100);

        if (destroyed) {
            std::this_thread::sleep_for(destruction_duration);
            destroyed->set_value();
        }
    }

    std::promise<void>* destroyed = nullptr;
};

// --------------------------------------------------------------------------
TEST_CASE("The worker threads are ended when the application is stopped")
{
    std::promise<void> destroyed;
    const auto thread_end = destroyed.get_future();
    beauty::application app;
    app.start();

    std::promise<void> object_created;
    app.post([&] {
        thread_local SlowThreadObject thread_object;
        thread_object.destroyed = &destroyed;
        object_created.set_value();
    });
    object_created.get_future().get();

    SUBCASE("With stop()") {
        app.stop();
    }

    SUBCASE("With wait(), stopped by a handler") {
        app.post([&app] { app.stop(); });
        app.wait();
    }

    SUBCASE("With start(), stopped by a handler") {
        std::promise<void> stopped;
        app.post([&] {
            app.stop();
            stopped.set_value();
        });
        stopped.get_future().get();
        app.start();
    }

    CHECK_EQ(thread_end.wait_for(std::chrono::seconds(0)), std::future_status::ready);
    thread_end.wait(); // It uses the local variables
}

// --------------------------------------------------------------------------
TEST_CASE("Stop waits for the handler of a thread calling run")
{
    constexpr auto handler_duration = std::chrono::milliseconds(200);

    std::promise<void> handler_started;
    std::atomic_bool is_handler_finished = false;
    beauty::application app; // Destroyed first, its handlers use the objects above

    SUBCASE("First run") {}

    SUBCASE("Run again after an exception") {
        app.post([] { throw std::runtime_error("From a handler"); });
        CHECK_THROWS_AS(app.run(), std::runtime_error);
    }

    app.post([&] {
        handler_started.set_value();
        std::this_thread::sleep_for(handler_duration);
        is_handler_finished = true;
    });
    std::thread runner([&app] { app.run(); });
    handler_started.get_future().wait();

    app.stop();
    CHECK(is_handler_finished);

    runner.join();
}

// --------------------------------------------------------------------------
// Maximum number of handlers running at the same time, each one on its own thread. One more than
// expected is posted: it must wait for the end of another one.
// --------------------------------------------------------------------------
static int
count_running_together(beauty::application& app, int expected_count)
{
    constexpr auto max_wait = std::chrono::seconds(5); // The threads may be slow to start
    constexpr auto extra_wait = std::chrono::milliseconds(200);

    const int handler_count = expected_count + 1;

    std::mutex mutex;
    std::condition_variable changed;
    int running_count = 0;
    int max_running_count = 0;
    int remaining_count = handler_count;
    for (int handler = 0; handler < handler_count; ++handler) {
        app.post([&] {
            std::unique_lock lock(mutex);
            ++running_count;
            max_running_count = std::max(max_running_count, running_count);
            changed.notify_all();

            // Keep this thread until all the expected ones are there, then a little more for
            // the one which must not be
            changed.wait_for(lock, max_wait, [&] { return max_running_count >= expected_count; });
            changed.wait_for(lock, extra_wait, [&] { return max_running_count > expected_count; });

            --running_count;
            --remaining_count;
            changed.notify_all();
        });
    }

    {
        std::unique_lock lock(mutex);
        changed.wait_for(lock, max_wait * handler_count, [&] { return remaining_count == 0; });
    }
    app.stop(); // No more handler using the local variables

    return max_running_count;
}

// --------------------------------------------------------------------------
// The previous workers must not stay with the new ones
// --------------------------------------------------------------------------
TEST_CASE("Application started again by a handler")
{
    constexpr auto timeout = std::chrono::seconds(2);

    std::promise<void> started_again;
    auto is_started_again = started_again.get_future().share();
    std::promise<void> handler_running;
    auto is_handler_running = handler_running.get_future().share();
    beauty::application app; // Destroyed first, its handlers use the objects above

    // Another handler is still running during the stop and the start
    app.start(2);
    app.post([&] {
        handler_running.set_value();
        is_started_again.wait_for(timeout);
    });

    int worker_count = 0;
    SUBCASE("Smaller pool") { worker_count = 1; }
    SUBCASE("Larger pool") { worker_count = 4; }

    app.post([&] {
        is_handler_running.wait_for(timeout);
        app.stop();
        app.start(worker_count);
        started_again.set_value();
    });
    REQUIRE_EQ(is_started_again.wait_for(timeout), std::future_status::ready);
    CHECK(app.is_started());

    CHECK_EQ(count_running_together(app, worker_count), worker_count);
}

// --------------------------------------------------------------------------
// run() only returns when the application is stopped, not when it is restarted
// --------------------------------------------------------------------------
TEST_CASE("Application started again by a handler of run")
{
    constexpr auto timeout = std::chrono::seconds(2);
    constexpr auto short_wait = std::chrono::milliseconds(100);

    std::promise<void> started_again;
    std::promise<void> handler_called;
    beauty::application app; // Destroyed first, its handlers use the objects above

    app.post([&] {
        app.stop();
        app.start();
        started_again.set_value();
    });
    auto run_ended = std::async(std::launch::async, [&app] { app.run(); });
    REQUIRE_EQ(started_again.get_future().wait_for(timeout), std::future_status::ready);

    app.post([&handler_called] { handler_called.set_value(); });
    CHECK_EQ(handler_called.get_future().wait_for(timeout), std::future_status::ready);
    CHECK_EQ(run_ended.wait_for(short_wait), std::future_status::timeout);

    app.stop();
    CHECK_EQ(run_ended.wait_for(timeout), std::future_status::ready);
}

// --------------------------------------------------------------------------
TEST_CASE("Application started then stopped again by a handler")
{
    constexpr auto timeout = std::chrono::seconds(2);

    beauty::application app;
    app.post([&app] {
        app.stop();
        app.start();
        app.stop();
    });
    auto run_ended = std::async(std::launch::async, [&app] { app.run(); });

    CHECK_EQ(run_ended.wait_for(timeout), std::future_status::ready);
    CHECK(app.is_stopped());
    app.stop();
}

// --------------------------------------------------------------------------
// A timer does not start again when its callback sees a stopped application
// --------------------------------------------------------------------------
TEST_CASE("The first handler sees a started application")
{
    constexpr auto timeout = std::chrono::seconds(2);
    constexpr int round_count = 50;
    constexpr int worker_count = 8; // The first ones run while the others are created

    int stopped_count = 0;
    for (int round = 0; round < round_count; ++round) {
        std::promise<bool> is_started;
        auto is_started_result = is_started.get_future();
        beauty::application app; // Destroyed first, its handlers use the objects above

        // This handler waits for the second start
        app.start();
        app.stop();
        app.post([&] { is_started.set_value(app.is_started()); });
        app.start(worker_count);

        REQUIRE_EQ(is_started_result.wait_for(timeout), std::future_status::ready);
        if (!is_started_result.get()) {
            ++stopped_count;
        }
    }

    CHECK_EQ(stopped_count, 0);
}

// --------------------------------------------------------------------------
// The event loop must not be restarted while a worker is still using it
// --------------------------------------------------------------------------
TEST_CASE("Run called while the handler which stopped the application is running")
{
    constexpr auto timeout = std::chrono::seconds(2);
    constexpr auto handler_duration = std::chrono::milliseconds(100);

    std::promise<void> stopped;
    beauty::application app; // Destroyed first, its handlers use the objects above

    bool is_started_again = false;
    int thread_count = 0;
    SUBCASE("Only stopped") {
        thread_count = 1; // The one of run()
    }
    SUBCASE("Started again") {
        is_started_again = true;
        thread_count = 2; // With the new worker
    }

    app.start();
    app.post([&] {
        app.stop();
        if (is_started_again) {
            app.start();
        }
        stopped.set_value();
        std::this_thread::sleep_for(handler_duration);
    });
    REQUIRE_EQ(stopped.get_future().wait_for(timeout), std::future_status::ready);

    auto run_ended = std::async(std::launch::async, [&app] { app.run(); });
    while (!app.is_started()) {
        std::this_thread::yield();
    }

    CHECK_EQ(count_running_together(app, thread_count), thread_count);
    CHECK_EQ(run_ended.wait_for(timeout), std::future_status::ready);
}
