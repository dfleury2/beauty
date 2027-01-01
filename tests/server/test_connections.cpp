#include <doctest/doctest.h>

#include <beauty/connections.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <thread>
#include <vector>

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

// --------------------------------------------------------------------------
struct SimpleConnection : beauty::connection
{
    void abandon() override {}
};

// --------------------------------------------------------------------------
TEST_CASE("Connections added at the same time do not exceed the limit")
{
    constexpr int round_count = 200;
    constexpr int thread_count = 4;
    constexpr std::size_t max_count = 2;

    for (int round = 0; round < round_count; ++round) {
        beauty::connections connections;
        std::atomic<int> ready_count{0};
        std::atomic<std::size_t> added_count{0};

        // Each thread adds its connection as soon as all the threads are ready
        std::vector<std::shared_ptr<SimpleConnection>> opened_connections;
        std::vector<std::thread> threads;
        for (int thread_index = 0; thread_index < thread_count; ++thread_index) {
            const auto connection = opened_connections.emplace_back(std::make_shared<SimpleConnection>());
            threads.emplace_back([&, connection] {
                ++ready_count;
                while (ready_count < thread_count) {
                }

                if (connections.add(connection, max_count)) {
                    ++added_count;
                }
            });
        }
        for (auto& thread : threads) {
            thread.join();
        }

        REQUIRE_EQ(added_count, max_count);
        REQUIRE_EQ(connections.size(), max_count);

        // The place of a closed connection is available again
        opened_connections.clear();
        REQUIRE_EQ(connections.size(), 0);
    }
}
