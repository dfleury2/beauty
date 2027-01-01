#include <beauty/client.hpp>

#include <boost/system/error_code.hpp>
#if BEAUTY_ENABLE_OPENSSL
#include <boost/asio/ssl/stream.hpp>
#endif

#include "session_client.hpp"

#include <memory>
#include <mutex>
#include <thread>

namespace beauty
{
// Protects the websocket clients, replaced while other threads use them.
// Not a member: a client can be copied.
static std::mutex websocket_client_mutex;

// Protects the HTTP sessions, for the same reasons
static std::mutex sessions_mutex;

// --------------------------------------------------------------------------
client::client() :
        _app(beauty::application::Instance())
{}

// --------------------------------------------------------------------------
client::client(beauty::application& app) :
        _app(app)
{}

#if BEAUTY_ENABLE_OPENSSL
// --------------------------------------------------------------------------
client::client(certificates&& c) :
        _app(beauty::application::Instance(std::move(c)))
{
}
#endif

// --------------------------------------------------------------------------
client::client_response
client::get_before(const beauty::duration& d, const std::string& url)
{
    // Set up an HTTP POST request message
    beauty::request request;
    request.method(beast::http::verb::get);

    return send_request(std::move(request), d, url);
}

// --------------------------------------------------------------------------
void
client::get_before(const beauty::duration& d, const std::string& url, client_cb&& cb)
{
    beauty::request request;
    request.method(beast::http::verb::get);

    send_request(std::move(request), d, url, std::move(cb));
}

// --------------------------------------------------------------------------
client::client_response
client::del_before(const beauty::duration& d, const std::string& url, std::string&& body)
{
    beauty::request request;
    request.method(beast::http::verb::delete_);
    request.body() = std::move(body);

    return send_request(std::move(request), d, url);
}

// --------------------------------------------------------------------------
void
client::del_before(const beauty::duration& d, const std::string& url, std::string&& body, client_cb&& cb)
{
    beauty::request request;
    request.method(beast::http::verb::delete_);
    request.body() = std::move(body);

    send_request(std::move(request), d, url, std::move(cb));
}

// --------------------------------------------------------------------------
client::client_response
client::post_before(const beauty::duration& d, const std::string& url,
        std::string&& body)
{
    beauty::request request;
    request.method(beast::http::verb::post);
    request.body() = std::move(body);

    return send_request(std::move(request), d, url);
}

// --------------------------------------------------------------------------
void
client::post_before(const beauty::duration& d, const std::string& url,
        std::string&& body, client_cb&& cb)
{
    beauty::request request;
    request.method(beast::http::verb::post);
    request.body() = std::move(body);

    send_request(std::move(request), d, url, std::move(cb));
}

// --------------------------------------------------------------------------
client::client_response
client::patch_before(const beauty::duration& d, const std::string& url,
        std::string&& body)
{
    beauty::request request;
    request.method(beast::http::verb::patch);
    request.body() = std::move(body);

    return send_request(std::move(request), d, url);
}

// --------------------------------------------------------------------------
void
client::patch_before(const beauty::duration& d, const std::string& url,
        std::string&& body, client_cb&& cb)
{
    beauty::request request;
    request.method(beast::http::verb::patch);
    request.body() = std::move(body);

    send_request(std::move(request), d, url, std::move(cb));
}

// --------------------------------------------------------------------------
client::client_response
client::put_before(const beauty::duration& d, const std::string& url,
        std::string&& body)
{
    // Set up an HTTP POST request message
    beauty::request request;
    request.method(beast::http::verb::put);
    request.body() = std::move(body);

    return send_request(std::move(request), d, url);
}

// --------------------------------------------------------------------------
void
client::put_before(const beauty::duration& d, const std::string& url,
        std::string&& body, client_cb&& cb)
{
    beauty::request request;
    request.method(beast::http::verb::put);
    request.body() = std::move(body);

    send_request(std::move(request), d, url, std::move(cb));
}

// --------------------------------------------------------------------------
// Synchronous request
// --------------------------------------------------------------------------
client::client_response
client::send_request(beauty::request&& req, const beauty::duration& d,
        const std::string& url)
{
    auto ioc = std::make_unique<asio::io_context>();

    boost::system::error_code ec;
    beauty::response response;

    try {
        std::shared_ptr<session_client_http> session_http;
#if BEAUTY_ENABLE_OPENSSL
        std::shared_ptr<session_client_https> session_https;
#endif
        auto request_url = beauty::url(url);
        if (!request_url.is_http() && !request_url.is_https()) {
            throw std::runtime_error("Not an HTTP URL");
        }

        if (request_url.is_https()) {
#if BEAUTY_ENABLE_OPENSSL
            session_https = std::make_shared<session_client_https>(*ioc,
                    _app.client_ssl_context());

            session_https->run(std::move(req), request_url, d, _body_limit);
#else
            throw std::runtime_error("OpenSSL is not activated");
#endif
        }
        else {
            session_http = std::make_shared<session_client_http>(*ioc);
            session_http->run(std::move(req), request_url, d, _body_limit);
        }

        ioc->restart();
        ioc->run();

        response = std::move(
#if BEAUTY_ENABLE_OPENSSL
                request_url.is_https() ? session_https->response():
#endif
                session_http->response());
    }
    catch(const boost::system::system_error& ex) {
        ec = ex.code();
    }
    catch(const std::exception&) {
        ec = boost::system::error_code(boost::system::errc::bad_address,
                boost::system::system_category());
    }

    // The system cannot interrupt a name resolution, and the destructor of the io_context waits
    // for its end: it must not delay the timeout
    if (ec == boost::system::errc::timed_out) {
        std::thread([ended_ioc = std::move(ioc)]() mutable { ended_ioc.reset(); }).detach();
    }

    return std::make_pair(ec, response);
}

// --------------------------------------------------------------------------
// Asynchronous request
// --------------------------------------------------------------------------
void
client::send_request(beauty::request&& req, const beauty::duration& d,
        const std::string& url, client_cb&& cb)
{
    try {
        if (!_app.is_started()) {
            _app.start();
        }

        const auto request_url = beauty::url(url);
        if (!request_url.is_http() && !request_url.is_https()) {
            throw std::runtime_error("Not an HTTP URL");
        }

        const auto server_key = request_url.host() + ":" + std::string(request_url.port_view());

        // Released before the callbacks of the user: they may send another request
        const std::lock_guard lock(sessions_mutex);

        if (request_url.is_https()) {
#if BEAUTY_ENABLE_OPENSSL
            auto& session = _sessions_https[server_key];
            if (!session) {
                // Create the session on first call to this server...
                session = std::make_shared<session_client_https>(
                        _app.ioc(), _app.client_ssl_context());
            }

            session->run(std::move(req), request_url, d, _body_limit, std::move(cb));
#else
            throw std::runtime_error("OpenSSL is not activated");
#endif
        }
        else {
            auto& session = _sessions_http[server_key];
            if (!session) {
                // Create the session on first call to this server...
                session = std::make_shared<session_client_http>(
                        _app.ioc());
            }

            session->run(std::move(req), request_url, d, _body_limit, std::move(cb));
        }
    }
    catch(const boost::system::system_error& ex) {
        cb(ex.code(), {});
    }
    catch(const std::exception&) {
        cb(boost::system::error_code(boost::system::errc::bad_address,
                boost::system::system_category()), {});
    }
}

// --------------------------------------------------------------------------
// WebSocket client management
// --------------------------------------------------------------------------
void
client::ws(const std::string& url, ws_handler&& handler)
{
    try {
        if (!_app.is_started()) {
            _app.start();
        }

        // Released after the unlock: they own the handlers of the user
        std::shared_ptr<websocket_client> previous;
#if BEAUTY_ENABLE_OPENSSL
        std::shared_ptr<websocket_client_ssl> previous_ssl;
#endif
        std::unique_lock lock(websocket_client_mutex);
        previous.swap(_websocket_client);
#if BEAUTY_ENABLE_OPENSSL
        previous_ssl.swap(_websocket_client_ssl);
#endif
        lock.unlock();

        // Each call opens a new connection. The handler is copied: it is still
        // needed below to report an error
        beauty::url ws_url(url);
        if (!ws_url.is_ws() && !ws_url.is_wss()) {
            throw std::runtime_error("Not a WebSocket URL");
        }

        if (ws_url.is_wss()) {
#if BEAUTY_ENABLE_OPENSSL
            const auto next = std::make_shared<websocket_client_ssl>(
                    _app.ioc(),
                    std::move(ws_url),
                    ws_handler(handler),
                    _app.client_ssl_context());
            lock.lock();
            _websocket_client_ssl = next;
            lock.unlock();

            next->run();
#else
            throw std::runtime_error("OpenSSL is not activated");
#endif
        }
        else {
            const auto next = std::make_shared<websocket_client>(
                    _app.ioc(),
                    std::move(ws_url),
                    ws_handler(handler));
            lock.lock();
            _websocket_client = next;
            lock.unlock();

            next->run();
        }
    }
    catch(const boost::system::system_error& ex) {
        handler.on_error(ex.code(), ex.what());
    }
    catch(const std::exception& ex) {
        handler.on_error(boost::system::error_code(boost::system::errc::bad_address,
                boost::system::system_category()), ex.what());
    }
}

// --------------------------------------------------------------------------
void
client::ws_connect()
{
    // Often called from a handler or a timer, while another thread sends a message
    std::unique_lock lock(websocket_client_mutex);

    // A closed connection cannot be used again: replace the client
#if BEAUTY_ENABLE_OPENSSL
    if (const auto previous = _websocket_client_ssl) {
        if (!previous->is_ended()) {
            return;
        }

        const auto next = std::make_shared<websocket_client_ssl>(
                _app.ioc(),
                beauty::url(previous->target_url()),
                ws_handler(previous->handler()),
                _app.client_ssl_context());
        _websocket_client_ssl = next;
        lock.unlock();

        return next->run();
    }
#endif
    if (const auto previous = _websocket_client) {
        if (!previous->is_ended()) {
            return;
        }

        const auto next = std::make_shared<websocket_client>(
                _app.ioc(),
                beauty::url(previous->target_url()),
                ws_handler(previous->handler()));
        _websocket_client = next;
        lock.unlock();

        next->run();
    }
}

// --------------------------------------------------------------------------
void
client::ws_send(std::string&& data)
{
    std::unique_lock lock(websocket_client_mutex);
    const auto current = _websocket_client;
#if BEAUTY_ENABLE_OPENSSL
    const auto current_ssl = _websocket_client_ssl;
#endif
    lock.unlock();

#if BEAUTY_ENABLE_OPENSSL
    if (current_ssl) {
        return current_ssl->send(std::move(data));
    }
#endif
    if (current) {
        current->send(std::move(data));
    }
}

// --------------------------------------------------------------------------
void
client::ws_close()
{
    std::unique_lock lock(websocket_client_mutex);
    const auto current = _websocket_client;
#if BEAUTY_ENABLE_OPENSSL
    const auto current_ssl = _websocket_client_ssl;
#endif
    lock.unlock();

#if BEAUTY_ENABLE_OPENSSL
    if (current_ssl) {
        return current_ssl->close();
    }
#endif
    if (current) {
        current->close();
    }
}

}
