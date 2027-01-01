#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>

#include <atomic>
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
TEST_CASE("Server stopped while it accepts connections")
{
    constexpr int round_count = 200;
    constexpr int client_count = 50;
    constexpr int delay_count = 40;
    constexpr auto delay_step = std::chrono::microseconds(10);

    // Read the errors reported by the server
    std::ostringstream errors;
    auto* previous_buffer = std::cerr.rdbuf(errors.rdbuf());

    for (int round = 0; round < round_count; ++round) {
        beauty::application app;
        beauty::server server(app);
        server.listen(0, "127.0.0.1");
        const asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"),
            static_cast<asio::ip::port_type>(server.port()));

        // Keep the only worker busy while the connections are waiting
        std::promise<void> clients_connected;
        app.post([&clients_connected] { clients_connected.get_future().wait(); });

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

    std::cerr.rdbuf(previous_buffer);

    INFO("Server errors: ", errors.str());
    CHECK_EQ(errors.str().find("accept:"), std::string::npos);
}
