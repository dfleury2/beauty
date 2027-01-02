#include <doctest/doctest.h>

#include <beauty/application.hpp>
#include <beauty/client.hpp>

#include <boost/asio.hpp>

#include <dlfcn.h>
#include <netdb.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace asio = boost::asio;

// --------------------------------------------------------------------------
// Simulate a DNS server which does not answer, until the end of the test
// --------------------------------------------------------------------------
struct slow_dns
{
    static constexpr auto host = "slow-dns.test";
    static constexpr auto max_duration = std::chrono::seconds(5);

    slow_dns()
    {
        // The resolution of the previous test may not be ended
        const std::lock_guard lock(mutex);
        is_answering = false;
    }
    ~slow_dns() { answer(); }

    static void answer()
    {
        const std::lock_guard lock(mutex);
        is_answering = true;
        answered.notify_all();
    }

    static void wait_answer()
    {
        std::unique_lock lock(mutex);
        answered.wait_for(lock, max_duration, [] { return is_answering; });
    }

    inline static std::mutex mutex;
    inline static std::condition_variable answered;
    inline static bool is_answering = true;
};

// --------------------------------------------------------------------------
// Replace the system function for the whole test program: the slow host is the local one
// --------------------------------------------------------------------------
extern "C" int
getaddrinfo(const char* node, const char* service, const addrinfo* hints, addrinfo** result)
{
    using getaddrinfo_function = int (*)(const char*, const char*, const addrinfo*, addrinfo**);
    static const auto system_getaddrinfo =
        reinterpret_cast<getaddrinfo_function>(::dlsym(RTLD_NEXT, "getaddrinfo"));

    const bool is_slow = node && std::string(node) == slow_dns::host;
    if (is_slow) {
        slow_dns::wait_answer();
        node = "127.0.0.1";
    }

    return system_getaddrinfo(node, service, hints, result);
}

// --------------------------------------------------------------------------
TEST_CASE("The timeout of a synchronous request includes the name resolution")
{
    using clock = std::chrono::steady_clock;

    constexpr auto request_timeout = std::chrono::milliseconds(200);
    constexpr auto max_duration = std::chrono::seconds(2);

    std::string scheme;
    SUBCASE("HTTP") { scheme = "http"; }
#if BEAUTY_ENABLE_OPENSSL
    SUBCASE("HTTPS") { scheme = "https"; }
#endif

    const slow_dns dns;
    beauty::application app;
    beauty::client client(app);

    const auto start = clock::now();
    const auto [ec, response] = client.get_before(request_timeout, scheme + "://" + slow_dns::host + "/");
    const auto duration = clock::now() - start;

    CHECK_EQ(ec, boost::system::errc::timed_out);
    CHECK_LT(duration, max_duration);
}

// --------------------------------------------------------------------------
// WebSocket client with a short timeout, counting the calls to on_error
// --------------------------------------------------------------------------
struct WebsocketTimeoutFixture
{
    void connect(const std::string& host)
    {
        constexpr auto connection_timeout = std::chrono::milliseconds(200);

        beauty::ws_handler handler;
        handler.on_error = [this](boost::system::error_code ec, const char*) {
            error = ec;
            ++error_count;
        };

        const auto port = std::to_string(listener.local_endpoint().port());
        auto client = std::make_shared<beauty::websocket_client>(
            ioc, beauty::url("ws://" + host + ":" + port + "/ws"), std::move(handler));
        auto timeouts = client->timeouts();
        timeouts.handshake_timeout = connection_timeout;
        client->timeouts(timeouts);
        client->run();
    }

    // False if the client still waits for its connection
    [[nodiscard]] bool wait_error()
    {
        constexpr auto max_duration = std::chrono::seconds(2);

        const auto deadline = std::chrono::steady_clock::now() + max_duration;
        while (error_count == 0 && ioc.run_one_until(deadline) != 0) {
        }

        return error_count != 0;
    }

    asio::io_context ioc;
    asio::ip::tcp::acceptor listener{ioc, {asio::ip::make_address("127.0.0.1"), 0}};

    boost::system::error_code error;
    int error_count{0};
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketTimeoutFixture, "The name resolution of a WebSocket client has a timeout")
{
    const slow_dns dns;
    connect(slow_dns::host);

    CHECK(wait_error());
    CHECK_EQ(error, asio::error::timed_out);

    // Too late: no connection, and no other error
    slow_dns::answer();
    ioc.run();
    CHECK_EQ(error_count, 1);

    boost::system::error_code ec;
    listener.non_blocking(true);
    listener.accept(ec);
    CHECK_EQ(ec, asio::error::would_block);
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(WebsocketTimeoutFixture, "The TCP connection of a WebSocket client has a timeout")
{
    constexpr int waiting_connection_count = 8;
    constexpr auto connection_duration = std::chrono::milliseconds(200);

    // The system does not answer anymore once the queue of the listener is full
    listener.listen(0);
    asio::io_context waiting_ioc;
    std::vector<asio::ip::tcp::socket> waiting_sockets;
    waiting_sockets.reserve(waiting_connection_count);
    for (int connection = 0; connection < waiting_connection_count; ++connection) {
        auto& socket = waiting_sockets.emplace_back(waiting_ioc);
        socket.async_connect(listener.local_endpoint(), [](boost::system::error_code) {});
    }
    waiting_ioc.run_for(connection_duration);

    connect("127.0.0.1");

    CHECK(wait_error());
    CHECK_EQ(error, asio::error::timed_out);
}
