#include <doctest/doctest.h>

#include <beauty/route.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/asio.hpp>

#include <cstddef>
#include <exception>
#include <memory>

namespace asio = boost::asio;

TEST_CASE("WebSocket server session handles a closed socket without escaping io_context::run")
{
    constexpr int attempts = 10;
    int escaped_exceptions = 0;

    for (int i = 0; i < attempts; ++i) {
        asio::io_context ioc;
        asio::ip::tcp::socket socket(ioc);
        socket.close();

        beauty::route route("/ws", beauty::ws_handler{});
        auto session = std::make_shared<beauty::basic_websocket_session<asio::ip::tcp::socket>>(
            std::move(socket), route);
        beauty::request request;

        asio::post(ioc, [session, request = std::move(request)]() mutable {
            session->run(request);
        });

        try {
            ioc.run();
        }
        catch (const std::exception&) {
            ++escaped_exceptions;
        }
    }

    INFO("closed socket attempts: ", attempts);
    CHECK_MESSAGE(escaped_exceptions == 0,
        escaped_exceptions, " exceptions escaped from io_context::run()");
}
