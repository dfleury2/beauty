#include <doctest/doctest.h>

#include <beauty/connections.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>

// --------------------------------------------------------------------------
// Connection with a long destruction, it is still registered in the meantime
// --------------------------------------------------------------------------
struct SlowConnection : beauty::connection
{
    SlowConnection(std::promise<void>& started, std::atomic<bool>& ended) :
        destruction_started(started),
        destruction_ended(ended)
    {}

    ~SlowConnection() override
    {
        constexpr auto destruction_duration = std::chrono::milliseconds(200);

        destruction_started.set_value();
        std::this_thread::sleep_for(destruction_duration);
        destruction_ended = true;
    }

    void abandon() override {}

    std::promise<void>& destruction_started;
    std::atomic<bool>& destruction_ended;
};

// --------------------------------------------------------------------------
// The user may release the last reference of a WebSocket session at any time.
// The connections are destroyed just after abandon_all(): a connection must not
// try to unregister itself afterwards.
// --------------------------------------------------------------------------
TEST_CASE("Connections wait for the one being destroyed by another thread")
{
    std::promise<void> destruction_started;
    std::atomic<bool> destruction_ended{false};

    beauty::connections connections;
    auto connection = std::make_shared<SlowConnection>(destruction_started, destruction_ended);
    connections.add(connection);

    std::thread user_thread([&connection] { connection.reset(); });
    destruction_started.get_future().wait();

    connections.abandon_all();
    CHECK(destruction_ended);

    user_thread.join();
}
