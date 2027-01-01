#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <beauty/timer.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "timer_resolution.hpp"
#include "wait_until.hpp"

using namespace std::chrono_literals;

// --------------------------------------------------------------------------
int main(int argc, char** argv)
{
    const beauty::test::fine_timer_resolution timer_resolution;

    return doctest::Context(argc, argv).run();
}

// --------------------------------------------------------------------------
namespace std {
template<typename T>
std::ostream& operator<<(std::ostream& os, const std::vector<T>& v)
{
    os << "[";
    for(size_t i = 0; i < v.size(); ++i) {
        os << (i ? ", " : "") << v[i];
    }
    return os << "]";
}

}

// --------------------------------------------------------------------------
TEST_CASE("Simple timer")
{
    beauty::start();

    std::atomic<bool> has_been_called = false;

    auto start = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point end;

    std::make_shared<beauty::timer>(100ms,
            [&] {
                end = std::chrono::steady_clock::now();
                has_been_called = true;
            })->start();

    REQUIRE(beauty::test::wait_until([&] { return has_been_called.load(); }));

    // The callbacks are over once the application is stopped
    beauty::stop();

    // Never early, but maybe late on a slow machine
    auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    CHECK_GE(delay, 90);
}

// --------------------------------------------------------------------------
TEST_CASE("Simple timer multiple time")
{
    beauty::start();

    std::atomic<int> call_count = 0;

    std::make_shared<beauty::timer>(50ms,
            [&] {
                ++call_count;
            }, true)->start();

    CHECK(beauty::test::wait_until([&] { return call_count >= 4; }));

    // The callbacks are over once the application is stopped
    beauty::stop();
}

// --------------------------------------------------------------------------
TEST_CASE("Two timers")
{
    beauty::start();

    std::vector<int> v;
    std::atomic<bool> is_last_called = false;

    std::make_shared<beauty::timer>(30ms,
            [&] {
                v.push_back(1);
            })->start();

    std::make_shared<beauty::timer>(130ms,
            [&] {
                v.push_back(2);
                is_last_called = true;
            })->start();

    CHECK(beauty::test::wait_until([&] { return is_last_called.load(); }));

    // The callbacks are over once the application is stopped
    beauty::stop();

    CHECK_EQ(v, std::vector<int>{1, 2});
}

// --------------------------------------------------------------------------
TEST_CASE("Nested timers")
{
    beauty::start();

    // Read during the test, while the callbacks may add a value
    std::vector<int> values;
    std::mutex values_mutex;
    const auto add_value = [&](int value) {
        const std::lock_guard lock(values_mutex);
        values.push_back(value);
    };
    const auto current_values = [&] {
        const std::lock_guard lock(values_mutex);
        return values;
    };

    SUBCASE("Using timer") {
        std::make_shared<beauty::timer>(50ms,
                [&] {
                    add_value(1);

                    std::make_shared<beauty::timer>(80ms,
                            [&] {
                                add_value(2);
                            })->start();

                })->start();

        CHECK(beauty::test::wait_until([&] { return current_values().size() >= 2; }));
        CHECK_EQ(current_values(), std::vector<int>{1, 2});
    }

    SUBCASE("Using beauty::after") {
        beauty::after(50ms,
                [&] {
                    add_value(1);

                    beauty::after(80ms,
                            [&] {
                                add_value(2);
                            });

                });

        CHECK(beauty::test::wait_until([&] { return current_values().size() >= 2; }));
        CHECK_EQ(current_values(), std::vector<int>{1, 2});
    }

    beauty::stop();
}

// --------------------------------------------------------------------------
TEST_CASE("Stopped timers")
{
    beauty::start();

    // Start a repeat each 50ms
    std::atomic<int> call_count = 0;
    auto t1 = beauty::repeat(50ms, [&call_count] { ++call_count; });

    // Wait for 2 repeat to trigger
    CHECK(beauty::test::wait_until([&] { return call_count >= 2; }));

    // Stop the repeat, and let a running callback end
    t1->stop();
    std::this_thread::sleep_for(200ms);
    const int first_stop_count = call_count;

    // Wait another 2 theoretical repeat
    std::this_thread::sleep_for(100ms);
    CHECK_EQ(call_count.load(), first_stop_count); // No increment, since stopped

    // Restart the repeat
    t1->start();

    // Wait another 2 repeat
    CHECK(beauty::test::wait_until([&] { return call_count >= first_stop_count + 2; }));

    // The timer is only present once in the app timers, and absent during its callback
    std::size_t registered_count = 0;
    CHECK(beauty::test::wait_until([&] {
        auto& application = beauty::application::Instance();
        const std::lock_guard lock(application.timers_mutex);
        registered_count = application.timers.size();

        return registered_count != 0;
    }));
    CHECK_EQ(registered_count, 1);

    // Double stop, and let a running callback end
    t1->stop();
    t1->stop();
    std::this_thread::sleep_for(200ms);
    const int second_stop_count = call_count;

    std::this_thread::sleep_for(100ms);
    CHECK_EQ(call_count.load(), second_stop_count);

    // A stopped timer is not kept by the application
    CHECK(beauty::application::Instance().timers.empty());

    beauty::stop();
}

// --------------------------------------------------------------------------
// Issue #68: timers started from several I/O threads are all registered in application::timers
TEST_CASE("Timers started concurrently")
{
    constexpr int thread_count = 4;
    constexpr std::size_t timer_count = 4000;
    constexpr auto timeout = 30s;

    beauty::start(thread_count);

    // Shared with the callbacks: some may outlive this test if it fails on timeout
    auto fired_count = std::make_shared<std::atomic<std::size_t>>(0);

    // Start each timer from one of the I/O threads
    for (std::size_t i = 0; i < timer_count; ++i) {
        beauty::post([fired_count] {
            beauty::after(1ms, [fired_count] { ++*fired_count; });
        });
    }

    // Wait for all the timers to fire
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (*fired_count < timer_count && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }

    CHECK_EQ(fired_count->load(), timer_count);

    // The finished timers are not kept by the application
    CHECK(beauty::application::Instance().timers.empty());

    // No registration is lost, with timers which cannot fire during the test
    auto started_count = std::make_shared<std::atomic<std::size_t>>(0);
    for (std::size_t i = 0; i < timer_count; ++i) {
        beauty::post([started_count] {
            beauty::after(1h, [] {});
            ++*started_count;
        });
    }
    while (*started_count < timer_count && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }

    CHECK_EQ(beauty::application::Instance().timers.size(), timer_count);

    beauty::stop();
}

// --------------------------------------------------------------------------
TEST_CASE("A timer can be started again by its own callback")
{
    beauty::start();

    int call_count = 0;
    std::weak_ptr<beauty::timer> weak_timer;
    std::promise<void> last_call;
    auto timer = std::make_shared<beauty::timer>(5ms, [&] {
        if (++call_count < 3) {
            weak_timer.lock()->start();
        }
        else {
            last_call.set_value();
        }
    });
    weak_timer = timer;
    timer->start();

    CHECK_EQ(last_call.get_future().wait_for(5s), std::future_status::ready);
    CHECK(beauty::application::Instance().timers.empty());

    beauty::stop();
}

// --------------------------------------------------------------------------
TEST_CASE("A repeated timer can be stopped by its own callback")
{
    beauty::start();

    std::atomic<int> call_count = 0;
    std::weak_ptr<beauty::timer> weak_timer;
    auto timer = std::make_shared<beauty::timer>(5ms, [&] {
        ++call_count;
        weak_timer.lock()->stop();
    }, true);
    weak_timer = timer;
    timer->start();

    CHECK(beauty::test::wait_until([&] { return call_count >= 1; }));

    // Wait for several theoretical repeats
    std::this_thread::sleep_for(100ms);

    CHECK_EQ(call_count.load(), 1);
    beauty::stop();
}

// --------------------------------------------------------------------------
TEST_CASE("Repeated timers can be stopped while other threads run them")
{
    constexpr int thread_count = 4;
    constexpr std::size_t timer_count = 500;

    beauty::start(thread_count);

    std::atomic<std::size_t> call_count = 0;
    std::vector<std::shared_ptr<beauty::timer>> timers;
    for (std::size_t index = 0; index < timer_count; ++index) {
        timers.push_back(beauty::repeat(1ms, [&call_count] { ++call_count; }));
    }
    CHECK(beauty::test::wait_until([&] { return call_count > timer_count; }));

    for (const auto& timer : timers) {
        timer->stop();
    }

    // Let the running callbacks end, no other one must follow
    std::this_thread::sleep_for(200ms);
    const std::size_t stopped_call_count = call_count;
    std::this_thread::sleep_for(50ms);

    CHECK_EQ(call_count.load(), stopped_call_count);
    beauty::stop();
}

// --------------------------------------------------------------------------
TEST_CASE("A repeated timer does not survive a stop of the application during its callback")
{
    beauty::start();

    std::atomic<int> call_count = 0;
    std::promise<void> first_call;
    beauty::repeat(5ms, [&] {
        if (++call_count == 1) {
            first_call.set_value();

            // Still running when the application is stopped
            (void)beauty::test::wait_until([] { return beauty::application::Instance().is_stopped(); });
            std::this_thread::sleep_for(50ms);
        }
    });
    REQUIRE_EQ(first_call.get_future().wait_for(5s), std::future_status::ready);
    beauty::stop();

    CHECK(beauty::application::Instance().timers.empty());

    // Wait for several theoretical repeats, with the application started again
    beauty::start();
    std::this_thread::sleep_for(100ms);
    beauty::stop();

    CHECK_EQ(call_count.load(), 1);
}

// --------------------------------------------------------------------------
TEST_CASE("Timers of an explicit application")
{
    beauty::application app;
    app.start();

    // Find the thread of this application
    std::promise<std::thread::id> worker_id;
    asio::post(app.ioc(), [&] { worker_id.set_value(std::this_thread::get_id()); });
    const std::thread::id expected_id = worker_id.get_future().get();

    std::promise<std::thread::id> timer_id;
    const auto on_timer = [&] { timer_id.set_value(std::this_thread::get_id()); };

    SUBCASE("Using timer") { std::make_shared<beauty::timer>(app, 5ms, on_timer)->start(); }
    SUBCASE("Using beauty::after") { beauty::after(app, 5ms, on_timer); }
    SUBCASE("Using beauty::after in seconds") { beauty::after(app, 0.005, on_timer); }

    auto fired = timer_id.get_future();
    REQUIRE_EQ(fired.wait_for(5s), std::future_status::ready);
    CHECK(fired.get() == expected_id);
}

// --------------------------------------------------------------------------
TEST_CASE("Repeated timers of an explicit application are stopped with it")
{
    beauty::application app;
    std::atomic<int> call_count = 0;
    const auto on_timer = [&] { ++call_count; };

    // Starts the application
    SUBCASE("Using a duration") { beauty::repeat(app, 5ms, on_timer); }
    SUBCASE("Using seconds") { beauty::repeat(app, 0.005, on_timer); }

    CHECK(beauty::test::wait_until([&] { return call_count >= 2; }));
    app.stop();
    const int stopped_call_count = call_count;
    CHECK(app.timers.empty());

    app.start();
    std::this_thread::sleep_for(50ms);
    CHECK_EQ(call_count.load(), stopped_call_count);
}

// --------------------------------------------------------------------------
TEST_CASE("Exception in the callback of a timer")
{
    beauty::application app;
    std::atomic<int> call_count = 0;
    const auto on_timer = [&] {
        ++call_count;
        throw std::runtime_error("timer error");
    };

    SUBCASE("A repeated timer goes on") {
        beauty::repeat(app, 5ms, on_timer);
        CHECK(beauty::test::wait_until([&] { return call_count >= 3; }));
    }

    SUBCASE("A repeated timer choosing when to stop goes on") {
        beauty::repeat(app, 5ms, [&]() -> bool {
            on_timer();
            return true;
        });
        CHECK(beauty::test::wait_until([&] { return call_count >= 3; }));
    }

    SUBCASE("A single timer is not repeated") {
        beauty::after(app, 5ms, on_timer);
        CHECK(beauty::test::wait_until([&] { return call_count >= 1; }));

        // Wait for several theoretical repeats
        std::this_thread::sleep_for(50ms);
        CHECK_EQ(call_count.load(), 1);
    }

    // The callbacks are over once the application is stopped
    app.stop();
}

// --------------------------------------------------------------------------
TEST_CASE("A timer of several weeks, in seconds, is not called at once")
{
    // Volatile: the compiler may hide an overflow when it knows the value
    const volatile double thirty_days = 30.0 * 24 * 3600;

    beauty::application app;
    std::atomic<int> call_count = 0;

    SUBCASE("Using beauty::after") { beauty::after(app, thirty_days, [&] { ++call_count; }); }
    SUBCASE("Using beauty::repeat") { beauty::repeat(app, thirty_days, [&] { ++call_count; }); }

    std::this_thread::sleep_for(50ms);
    CHECK_EQ(call_count.load(), 0);

    // The callbacks are over once the application is stopped
    app.stop();
}
