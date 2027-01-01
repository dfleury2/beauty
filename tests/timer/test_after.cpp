#include <doctest/doctest.h>

#include <beauty/timer.hpp>

#include <atomic>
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
TEST_CASE("After duration timer")
{
    beauty::start();

    std::atomic<bool> has_been_called = false;

    auto start = std::chrono::steady_clock::now();
    auto end = start;

    beauty::after(std::chrono::milliseconds(100),
        [&] {
            end = std::chrono::steady_clock::now();
            has_been_called = true;
    });

    CHECK(beauty::test::wait_until([&] { return has_been_called.load(); }));

    // The callbacks are over once the application is stopped
    beauty::stop();

    // Never early, but maybe late on a slow machine
    auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    CHECK_GE(delay, 95);
}

// --------------------------------------------------------------------------
TEST_CASE("After seconds timer")
{
    beauty::start();

    std::atomic<bool> has_been_called = false;
    auto start = std::chrono::steady_clock::now();
    auto end = start;

    beauty::after(0.250, [&] {
        end = std::chrono::steady_clock::now();
        has_been_called = true;
    });

    CHECK(beauty::test::wait_until([&] { return has_been_called.load(); }));

    // The callbacks are over once the application is stopped
    beauty::stop();

    // Never early, but maybe late on a slow machine
    auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();
    CHECK_GE(delay, 245);
}
