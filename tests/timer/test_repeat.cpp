#include <doctest/doctest.h>

#include <beauty/timer.hpp>

#include <vector>
#include <iostream>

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

    int called = 0;

    beauty::repeat(std::chrono::milliseconds(40),
        [&] {
            ++called;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(130));

    // The callbacks are over once the application is stopped
    beauty::stop();

    CHECK_EQ(called, 3);
}

// --------------------------------------------------------------------------
TEST_CASE("Repeat timer but stop")
{
    beauty::start();

    int call = 0;

    beauty::repeat(std::chrono::milliseconds(40),
        [&] {
            ++call;
            if (call == 2) {
                return false;
            }
            return true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(160));

    // The callbacks are over once the application is stopped
    beauty::stop();

    CHECK_EQ(call, 2);
}
