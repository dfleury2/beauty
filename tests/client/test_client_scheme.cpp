#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <chrono>
#include <future>
#include <string>
#include <utility>

// --------------------------------------------------------------------------
// Server without TLS: a request for a secure URL must never be accepted by it
// --------------------------------------------------------------------------
struct ClientSchemeFixture
{
    ClientSchemeFixture()
    {
        server.add_route("/").get([](const beauty::request&, beauty::response& response) {
            response.body() = "clear";
        });
        server.add_route("/ws").ws({});
        server.listen(0, "127.0.0.1");
    }

    std::string url(const std::string& scheme, const std::string& path) const
    {
        return scheme + "://127.0.0.1:" + std::to_string(server.port()) + path;
    }

    // Same result expected from a synchronous and an asynchronous request
    bool is_http_accepted(const std::string& scheme)
    {
        const auto [sync_error, sync_response] = client.get_before(timeout, url(scheme, "/"));

        std::promise<boost::system::error_code> async_result;
        client.get_before(timeout, url(scheme, "/"), [&](boost::system::error_code ec, beauty::response&&) {
            async_result.set_value(ec);
        });
        const auto async_error = async_result.get_future().get();
        CHECK_EQ(sync_error.failed(), async_error.failed());

        return !sync_error && sync_response.body() == "clear";
    }

    bool is_websocket_accepted(const std::string& scheme)
    {
        std::promise<bool> result;
        beauty::ws_handler handler;
        handler.on_connect = [&result](const beauty::ws_context&) { result.set_value(true); };
        handler.on_error = [&result](boost::system::error_code, const char*) { result.set_value(false); };
        beauty::application ws_app; // Destroyed first, its handlers use the result
        beauty::client ws_client(ws_app);
        ws_client.ws(url(scheme, "/ws"), std::move(handler));

        auto is_accepted = result.get_future();
        REQUIRE(is_accepted.wait_for(timeout) == std::future_status::ready);

        return is_accepted.get();
    }

    static constexpr auto timeout = std::chrono::seconds(5);

    beauty::application server_app;
    beauty::server server{server_app};
    beauty::application client_app;
    beauty::client client{client_app};
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientSchemeFixture, "HTTP client - scheme of the URL")
{
    // Not case-sensitive
    CHECK(is_http_accepted("http"));
    CHECK(is_http_accepted("HTTP"));
    CHECK_FALSE(is_http_accepted("https"));
    CHECK_FALSE(is_http_accepted("HTTPS"));

    // Not an HTTP one
    CHECK_FALSE(is_http_accepted("wss"));
    CHECK_FALSE(is_http_accepted("ws"));
    CHECK_FALSE(is_http_accepted("unknown"));
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(ClientSchemeFixture, "Websocket client - scheme of the URL")
{
    // Not case-sensitive
    CHECK(is_websocket_accepted("ws"));
    CHECK(is_websocket_accepted("WS"));
    CHECK_FALSE(is_websocket_accepted("wss"));
    CHECK_FALSE(is_websocket_accepted("WSS"));

    // Not a WebSocket one
    CHECK_FALSE(is_websocket_accepted("https"));
    CHECK_FALSE(is_websocket_accepted("http"));
    CHECK_FALSE(is_websocket_accepted("unknown"));
}
