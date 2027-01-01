#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/signal.hpp>

#include <atomic>
#include <stdexcept>

#ifdef __linux__
#include <csignal>
#include <unistd.h>
#endif

#include "wait_until.hpp"

// --------------------------------------------------------------------------
TEST_CASE("One signal")
{
#if LINUX
    beauty::start();

    bool has_been_called = false;

    beauty::signal(SIGUSR1,
        [&](int signal) {
            has_been_called = !has_been_called;
            CHECK_EQ(signal, SIGUSR1);
    });

    CHECK_FALSE(has_been_called);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ::kill(getpid(), SIGUSR1);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(has_been_called);

    ::kill(getpid(), SIGUSR1);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_FALSE(has_been_called);

    beauty::stop();
#endif
}

// --------------------------------------------------------------------------
TEST_CASE("Two signal on one signal set")
{
#if LINUX
    beauty::start();

    bool sigusr1_has_been_called = false;
    bool sigusr2_has_been_called = false;

    beauty::signal({SIGUSR1, SIGUSR2},
        [&](int signal) {
            switch(signal) {
            case SIGUSR1: sigusr1_has_been_called = true; break;
            case SIGUSR2: sigusr2_has_been_called = true; break;
            }
        });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ::kill(getpid(), SIGUSR1);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ::kill(getpid(), SIGUSR2);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(sigusr1_has_been_called);
    CHECK(sigusr2_has_been_called);

    beauty::stop();
#endif
}

// --------------------------------------------------------------------------
TEST_CASE("One signal on two signal set")
{
#if LINUX
    beauty::start();

    bool sigusr1_has_been_called = false;
    bool sigusr2_has_been_called = false;

    beauty::signal(SIGUSR1, [&](int signal) { sigusr1_has_been_called = !sigusr1_has_been_called; });
    beauty::signal(SIGUSR2, [&](int signal) { sigusr2_has_been_called = !sigusr2_has_been_called; });

    SUBCASE("First signal") {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ::kill(getpid(), SIGUSR1);

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ::kill(getpid(), SIGUSR2);

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(sigusr1_has_been_called);
        CHECK(sigusr2_has_been_called);
    }

    SUBCASE("Second signal") {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ::kill(getpid(), SIGUSR1);

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ::kill(getpid(), SIGUSR2);

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK_FALSE(sigusr1_has_been_called);
        CHECK_FALSE(sigusr2_has_been_called);
    }

    beauty::stop();
#endif
}

// --------------------------------------------------------------------------
// Otherwise the next signal has its default action: the end of the program
// --------------------------------------------------------------------------
TEST_CASE("Signal still handled after an exception in its callback")
{
#ifdef __linux__
    constexpr int signal_count = 2;

    beauty::start();

    std::atomic<int> call_count = 0;
    beauty::signal(SIGUSR1, [&](int) {
        ++call_count;
        throw std::runtime_error("signal error");
    });

    for (int expected_count = 1; expected_count <= signal_count; ++expected_count) {
        ::kill(getpid(), SIGUSR1);
        CHECK(beauty::test::wait_until([&] { return call_count == expected_count; }));
    }

    beauty::stop();
#endif
}
