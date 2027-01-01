#pragma once

#include <chrono>
#include <thread>

namespace beauty::test {
// --------------------------------------------------------------------------
// Waits for an event instead of a fixed delay: the machine running the tests may be very slow.
// Returns false if the event does not come.
template<typename Condition>
[[nodiscard]] bool wait_until(Condition&& condition)
{
    constexpr auto timeout = std::chrono::seconds(10);
    constexpr auto check_period = std::chrono::milliseconds(1);

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(check_period);
    }

    return true;
}
}
