#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>

#include <chrono>
#include <future>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace asio = boost::asio;

// --------------------------------------------------------------------------
// Alone in its executable: the program may crash, without any other test result
// --------------------------------------------------------------------------
struct ServerStopFixture
{
    ServerStopFixture() : previous_buffer(std::cerr.rdbuf(errors.rdbuf())) {}
    ~ServerStopFixture() { std::cerr.rdbuf(previous_buffer); }

    // The only worker accepts many connections during the stop
    static void stop_while_accepting(beauty::application& app, beauty::server& server, int round)
    {
        constexpr int client_count = 50;
        constexpr int delay_count = 40;
        constexpr auto delay_step = std::chrono::microseconds(10);

        server.listen(0, "127.0.0.1");
        const asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"),
            static_cast<asio::ip::port_type>(server.port()));

        // Keep the worker busy while the connections are waiting
        std::promise<void> clients_connected;
        auto are_clients_connected = clients_connected.get_future().share();
        app.post([are_clients_connected] { are_clients_connected.wait(); });

        asio::io_context client_ioc;
        std::vector<asio::ip::tcp::socket> clients;
        for (int client_index = 0; client_index < client_count; ++client_index) {
            clients.emplace_back(client_ioc).connect(endpoint);
        }
        clients_connected.set_value();

        // Stop at various steps of the connections, a sleep would be too long
        const auto stop_time = std::chrono::steady_clock::now() + (round % delay_count) * delay_step;
        while (std::chrono::steady_clock::now() < stop_time) {
        }
        server.stop();
    }

    static constexpr int round_count = 200;

    std::ostringstream errors; // Reported by the server
    std::streambuf* previous_buffer;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ServerStopFixture, "Server stopped while it accepts connections")
{
    for (int round = 0; round < round_count; ++round) {
        beauty::application app;
        beauty::server server(app);

        stop_while_accepting(app, server, round);
    }

    INFO("Server errors: ", errors.str());
    CHECK_EQ(errors.str().find("accept:"), std::string::npos);
}

// --------------------------------------------------------------------------
// The worker is not stopped by the server
// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ServerStopFixture, "Server stopped while it accepts connections, external io_context")
{
    for (int round = 0; round < round_count; ++round) {
        asio::io_context ioc;
        beauty::application app(ioc);
        beauty::server server(app);
        std::thread worker([&ioc] { ioc.run(); });

        stop_while_accepting(app, server, round);

        // The connections use the server until their end
        ioc.stop();
        worker.join();
    }

    INFO("Server errors: ", errors.str());
    CHECK_EQ(errors.str().find("accept:"), std::string::npos);
}
