#include <doctest/doctest.h>

#include <beauty/timer.hpp>

#include <atomic>
#include <chrono>
#include <vector>
#include <iostream>

#include "wait_until.hpp"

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
TEST_CASE("Repeat timer")
{
    beauty::start();

    std::atomic<int> called = 0;
    const auto start = std::chrono::steady_clock::now();

    beauty::repeat(std::chrono::milliseconds(40),
        [&] {
            ++called;
    });
    CHECK(beauty::test::wait_until([&] { return called >= 3; }));
    const auto delay = std::chrono::steady_clock::now() - start;

    // The callbacks are over once the application is stopped
    beauty::stop();

    // Never early, but maybe late on a slow machine
    CHECK_GE(std::chrono::duration_cast<std::chrono::milliseconds>(delay).count(), 115);
}

// --------------------------------------------------------------------------
TEST_CASE("Repeat timer but stop")
{
    beauty::start();

    std::atomic<int> call = 0;

    beauty::repeat(std::chrono::milliseconds(40),
        [&] {
            ++call;
            if (call == 2) {
                return false;
            }
            return true;
    });
    CHECK(beauty::test::wait_until([&] { return call >= 2; }));

    // Wait for another theoretical repeat
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    // The callbacks are over once the application is stopped
    beauty::stop();

    CHECK_EQ(call.load(), 2);
}
