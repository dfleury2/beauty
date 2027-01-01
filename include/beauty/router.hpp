#pragma once

#include <beauty/connections.hpp>
#include <beauty/route.hpp>
#include <beauty/export.hpp>

#include <boost/beast.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace beast = boost::beast;

namespace beauty
{
// --------------------------------------------------------------------------
class BEAUTY_EXPORT router {
public:
    using routes = std::unordered_map<beast::http::verb, std::vector<route>>;

    router() = default;
    ~router();

    // Throws std::logic_error once the routes are locked
    void add_route(beast::http::verb v, route&& r);

    // The connections keep references on the routes: they must not move anymore
    void lock_routes() noexcept { _are_routes_locked = true; }

    // Connections using these routes, abandoned when the router is destroyed
    [[nodiscard]] beauty::connections& connections() const noexcept { return _connections; }

    // The GET routes answer to the HEAD requests, unless there are HEAD routes
    routes::const_iterator find(beast::http::verb v) const noexcept;

    // Maximum size of the request bodies in bytes, for the routes without their own limit
    [[nodiscard]] std::uint64_t body_limit() const noexcept { return _body_limit; }
    void body_limit(std::uint64_t limit) noexcept { _body_limit = limit; }

    // Body limit of the route matching this request target
    [[nodiscard]] std::uint64_t body_limit(beast::http::verb v, std::string_view target) const noexcept;

    // Maximum time to wait for the client, see server::timeout()
    [[nodiscard]] std::chrono::steady_clock::duration timeout() const noexcept { return _timeout; }
    void timeout(std::chrono::steady_clock::duration duration) noexcept { _timeout = duration; }

    // Maximum size of the messages waiting to be sent, see server::ws_queue_limit()
    [[nodiscard]] std::size_t ws_queue_limit() const noexcept { return _ws_queue_limit; }
    void ws_queue_limit(std::size_t limit) noexcept { _ws_queue_limit = limit; }

    // Empty without limit, see server::max_connections()
    [[nodiscard]] const std::optional<std::size_t>& max_connections() const noexcept { return _max_connections; }
    void max_connections(std::size_t count) noexcept { _max_connections = count; }

    // Send the message of the route exceptions, see server::expose_exceptions()
    [[nodiscard]] bool expose_exceptions() const noexcept { return _expose_exceptions; }
    void expose_exceptions(bool enabled) noexcept { _expose_exceptions = enabled; }

    // Timeout of the route matching this request target
    [[nodiscard]] std::chrono::steady_clock::duration
    timeout(beast::http::verb v, std::string_view target) const noexcept;

    // Methods of the HTTP routes matching this request target, as in the Allow header: "GET, HEAD"
    [[nodiscard]] std::string allowed_methods(std::string_view target) const;

    routes::const_iterator begin() const noexcept { return _routes.begin(); }
    routes::const_iterator end() const noexcept { return _routes.end(); }

private:
    // Same order as the request handling: the first matching route is the one called
    [[nodiscard]] const route* find_route(beast::http::verb v, std::string_view target) const noexcept;

private:
    static constexpr std::uint64_t default_body_limit = 10 * 1024 * 1024; // 10 MiB
    static constexpr auto default_timeout = std::chrono::seconds(60);

    routes      _routes;
    bool        _are_routes_locked{false};
    std::uint64_t _body_limit{default_body_limit};
    std::chrono::steady_clock::duration _timeout{default_timeout};
    std::size_t _ws_queue_limit{default_ws_queue_limit};
    std::optional<std::size_t> _max_connections;
    bool        _expose_exceptions{true};
    mutable beauty::connections _connections;
};

}
