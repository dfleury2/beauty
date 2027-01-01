#pragma once

#include <beauty/application.hpp>
#include <beauty/route.hpp>
#include <beauty/router.hpp>
#include <beauty/acceptor.hpp>
#include <beauty/endpoint.hpp>
#include <beauty/swagger.hpp>
#include <beauty/export.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace beauty
{
// --------------------------------------------------------------------------
// Settings of a server route, with its optional swagger description
// --------------------------------------------------------------------------
struct server_route_info {
    // Maximum size of the request body in bytes, server::body_limit() if empty
    std::optional<std::uint64_t> body_limit;

    beauty::route_info route_info;

    // Maximum time to wait for the client between two parts of the request or response body,
    // server::timeout() if empty. It does not limit the time taken by the route itself.
    std::optional<std::chrono::steady_clock::duration> timeout;
};

// --------------------------------------------------------------------------
class BEAUTY_EXPORT server
{
public:
    // Avoid PATH duplication when adding multiple verbs to the same route (PATH)
    // First step before refactoring to make the route the key for the router
    class server_route {
    public:
        server_route(server& s, std::string path) : _server(s), _path(std::move(path))
        {}

        // Http verbs
        server_route& get(route_cb&& cb) { _server.get(_path, std::move(cb)); return *this; };
        server_route& get(const route_info& route_info, route_cb&& cb)
        {  _server.get(_path, route_info, std::move(cb)); return *this; }
        server_route& get(const server_route_info& info, route_cb&& cb)
        { return add_route(beast::http::verb::get, info, std::move(cb)); }

        server_route& put(route_cb&& cb) { _server.put(_path, std::move(cb)); return *this; };
        server_route& put(const route_info& route_info, route_cb&& cb)
        {  _server.put(_path, route_info, std::move(cb)); return *this; }
        server_route& put(const server_route_info& info, route_cb&& cb)
        { return add_route(beast::http::verb::put, info, std::move(cb)); }

        server_route& post(route_cb&& cb) { _server.post(_path, std::move(cb)); return *this; };
        server_route& post(const route_info& route_info, route_cb&& cb)
        {  _server.post(_path, route_info, std::move(cb)); return *this; }
        server_route& post(const server_route_info& info, route_cb&& cb)
        { return add_route(beast::http::verb::post, info, std::move(cb)); }

        server_route& patch(route_cb&& cb) { _server.patch(_path, std::move(cb)); return *this; };
        server_route& patch(const route_info& route_info, route_cb&& cb)
        {  _server.patch(_path, route_info, std::move(cb)); return *this; }
        server_route& patch(const server_route_info& info, route_cb&& cb)
        { return add_route(beast::http::verb::patch, info, std::move(cb)); }

        server_route& options(route_cb&& cb) { _server.options(_path, std::move(cb)); return *this; };
        server_route& options(const route_info& route_info, route_cb&& cb)
        {  _server.options(_path, route_info, std::move(cb)); return *this; }
        server_route& options(const server_route_info& info, route_cb&& cb)
        { return add_route(beast::http::verb::options, info, std::move(cb)); }

        server_route& del(route_cb&& cb) { _server.del(_path, std::move(cb)); return *this; };
        server_route& del(const route_info& route_info, route_cb&& cb)
        {  _server.del(_path, route_info, std::move(cb)); return *this; }
        server_route& del(const server_route_info& info, route_cb&& cb)
        { return add_route(beast::http::verb::delete_, info, std::move(cb)); }

        // Websocket
        server_route& ws(ws_handler&& handler) { _server.ws(_path, std::move(handler)); return *this;}

    private:
        // Not exported with the server: a nested class has its own export
        BEAUTY_EXPORT server_route& add_route(beast::http::verb verb, const server_route_info& info, route_cb&& cb);

    private:
        server& _server;
        std::string _path;
    };

public:
    server();
    explicit server(beauty::application& app);
#if BEAUTY_ENABLE_OPENSSL
    // Uses the global application, its first user chooses its certificates. Throws
    // std::runtime_error if it was created without: use server(application&) in this case.
    explicit server(certificates&& c) :
            _app(beauty::application::Instance(std::move(c)))
    {
        // Never accept unencrypted connections instead of TLS
        if (!_app.is_ssl_activated()) {
            throw std::runtime_error("beauty::server: the global application was created without certificates");
        }
    }
#endif
    ~server();

    server(const server&) = delete;
    server& operator=(const server&) = delete;

    server(server&&) = delete;
    server& operator=(server&&) = delete;

    server& concurrency(int concurrency) { _concurrency = concurrency; return *this; }

    // Maximum size of the request bodies in bytes, for the routes without their own limit.
    // Must be called before listen().
    server& body_limit(std::uint64_t limit) { _router.body_limit(limit); return *this; }

    // Maximum time to wait for the client, 60 seconds by default. Its connection is closed
    // afterwards. It applies to a whole request header (including the time between two requests),
    // then between two parts of a body.
    // The time taken by the routes is not limited, and WebSockets have their own timeouts.
    // Must be called before listen().
    server& timeout(std::chrono::steady_clock::duration duration)
    { _router.timeout(duration); return *this; }

    // Maximum size in bytes of the messages waiting to be sent to a WebSocket client, 1 MiB by
    // default. The client is too slow above it: on_error is called, then the connection is closed.
    // The message being sent is not counted, a single message can be bigger than this limit.
    // Must be called before listen().
    server& ws_queue_limit(std::size_t limit) { _router.ws_queue_limit(limit); return *this; }

    // Maximum number of open connections, HTTP and WebSocket, without limit by default. Above it,
    // the new connections are closed at once, without response.
    // Must be called before listen().
    server& max_connections(std::size_t count) { _router.max_connections(count); return *this; }

    // Send the message of the exceptions thrown by the routes to the client, enabled by default.
    // It may contain internal information (path, SQL request...): should be disabled on a public
    // server. The message of a beauty::exception is always sent.
    // Must be called before listen().
    server& expose_exceptions(bool enabled) { _router.expose_exceptions(enabled); return *this; }

    // All the routes must be added before listen(), even if the server is stopped afterwards:
    // std::logic_error is thrown otherwise.
    server_route add_route(const std::string& path) { return {*this, path}; }

    // Legacy API, should not be used anymore to avoid PATH duplication
    server& get(const std::string& path, route_cb&& cb);
    server& get(const std::string& path, const route_info& route_info, route_cb&& cb);
    server& put(const std::string& path, route_cb&& cb);
    server& put(const std::string& path, const route_info& route_info, route_cb&& cb);
    server& patch(const std::string& path, route_cb&& cb);
    server& patch(const std::string& path, const route_info& route_info, route_cb&& cb);
    server& post(const std::string& path, route_cb&& cb);
    server& post(const std::string& path, const route_info& route_info, route_cb&& cb);
    server& options(const std::string& path, route_cb&& cb);
    server& options(const std::string& path, const route_info& route_info, route_cb&& cb);
    server& del(const std::string& path, route_cb&& cb);
    server& del(const std::string& path, const route_info& route_info, route_cb&& cb);

    server& ws(const std::string& path, ws_handler&& handler);

    // Address may be an ip address or a hostname such as localhost, in which case both IPv4 and
    // IPv6 interfaces will be listened to. Empty string will listen on any address (0.0.0.0 on
    // IPv4 and [::] on IPv6).
    void listen(int port = 0, const std::string& address = "0.0.0.0");
    void stop();
    void run();
    void wait();

    const std::vector<beauty::endpoint>& endpoints() { return _endpoints; }

    const beauty::endpoint& endpoint() const {
        return _endpoints.empty() ? _empty_endpoint : _endpoints.front();
    }

    int port() const { return endpoint().port(); }

    const beauty::router& router() const noexcept { return _router; }

    const beauty::server_info& info() const noexcept { return _server_info; }
    void info(const beauty::server_info& info) { _server_info = info; }

    // Adds a route: must be called before listen()
    void enable_swagger(const char* swagger_entrypoint = "/swagger");

private:
    beauty::application&    _app;
    int                     _concurrency{1};
    beauty::router          _router;
    // One acceptor for each resolved endpoint
    std::vector<std::shared_ptr<beauty::acceptor>> _acceptors;
    std::vector<beauty::endpoint>                  _endpoints;
    beauty::endpoint        _empty_endpoint;

    beauty::server_info     _server_info;
};

}
