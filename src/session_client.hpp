#pragma once

// Only there to split the client.cpp file
// Should be included only there

#include <boost/version.hpp>
#include <boost/asio/ip/tcp.hpp>
#if BEAUTY_ENABLE_OPENSSL
#include <boost/asio/ssl.hpp>
#endif

#include <algorithm>
#include <deque>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

namespace beauty
{
// --------------------------------------------------------------------------
template<bool SSL>
class session_client : public std::enable_shared_from_this<session_client<SSL>>
{
public:
#if BEAUTY_ENABLE_OPENSSL
    using stream_type = std::conditional_t<SSL,
            asio::ssl::stream<asio::ip::tcp::socket>,
            void*>;
#else
    using stream_type = void*;
#endif

private:
    // Store all information on a request
    struct request_context {
        request_context(const asio::any_io_executor& executor, std::uint64_t body_limit) :
            timer(executor),
            body_limit(body_limit)
        {}

        // A parser reads only one response
        void reset_response() {
            response.emplace();
            response->body_limit(body_limit);

            // The size of the body may be announced, but it is never sent
            const bool is_head = request.method() == beast::http::verb::head;
            response->skip(is_head);
        }

        asio::steady_timer      timer;
        std::atomic_bool        too_late{false}; // Request completed, by response or failure

        beauty::url             url;
        beauty::request         request;
        std::uint64_t           body_limit;
        std::optional<beast::http::response_parser<beast::http::string_body>> response;

        client::client_cb       cb;

        static
        std::shared_ptr<request_context> Create(const asio::any_io_executor& executor, beauty::request&& req,
                const beauty::url& url, const beauty::duration& d, std::uint64_t body_limit,
                std::optional<client::client_cb> cb = {}) {

            // Create a request context to pass on each callback
            auto req_ctx = std::make_shared<request_context>(executor, body_limit);

            req_ctx->url = url;

            // Set up an HTTP GET request message
            req_ctx->request = std::move(req);
            req_ctx->request.version(11);
            req_ctx->request.target(std::string(url.path()) + std::string(url.query()));
            req_ctx->request.set(beast::http::field::host, url.host_header());
            req_ctx->request.set(beast::http::field::user_agent, BEAUTY_PROJECT_VERSION);

            // The one already set on the request is kept
            const auto authorization = url.authorization_header();
            if (!authorization.empty() && req_ctx->request.count(beast::http::field::authorization) == 0) {
                req_ctx->request.set(beast::http::field::authorization, authorization);
            }

            req_ctx->request.prepare_payload();

            req_ctx->reset_response();

            if (cb) {
                req_ctx->cb = std::move(*cb);
            }

            if (d.count()) {
                req_ctx->timer.expires_after(d);
            }

            return req_ctx;
        }
    };

public:
    template<bool U = SSL, typename std::enable_if_t<!U, int> = 0>
    explicit session_client(asio::io_context& ioc) :
            _strand(asio::make_strand(ioc)),
            _resolver(_strand),
            _socket(_strand)
    {}

#if BEAUTY_ENABLE_OPENSSL
    template<bool U = SSL, typename std::enable_if_t<U, int> = 0>
    session_client(asio::io_context& ioc, asio::ssl::context& ctx) :
            _strand(asio::make_strand(ioc)),
            _resolver(_strand),
            _socket(_strand),
            _ssl_context(&ctx),
            _stream(std::in_place, _strand, ctx)
    {}
#endif

    ~session_client() { close_connection(); }

    void run(beauty::request&& req, const beauty::url& url, const beauty::duration& d,
            std::uint64_t body_limit)
    {
        // Create a request context to pass on each callback
        auto req_ctx = request_context::Create(_strand, std::move(req), url, d, body_limit);

        run(req_ctx);
    }

    // Start the asynchronous request
    void run(beauty::request&& req, const beauty::url& url, const beauty::duration& d,
            std::uint64_t body_limit, client::client_cb&& cb)
    {
        // Create a request context to pass on each callback
        auto req_ctx = request_context::Create(_strand, std::move(req), url, d, body_limit, std::move(cb));

        run(req_ctx);
    }

    // Start the asynchronous request. Always deferred: it can be called from any
    // thread, or from the callback of another request.
    void run(std::shared_ptr<request_context> req_ctx)
    {
        asio::post(_strand, [me = this->shared_from_this(), req_ctx] { me->start(req_ctx); });
    }

    void start(const std::shared_ptr<request_context>& req_ctx)
    {
        if (req_ctx->timer.expiry() != asio::steady_timer::time_point()) {
            req_ctx->timer.async_wait(
                [me = this->shared_from_this(), req_ctx](const boost::system::error_code& ec) {
                    me->on_timer(ec, req_ctx);
                });
        }

        bool connection_required = false;
        if constexpr(SSL) {
            //std::cout << "session_client:" << __LINE__ << " : Connection required ? " << _requests.empty() << " && " << !_stream.next_layer().is_open() << std::endl;
#if BEAUTY_ENABLE_OPENSSL
            connection_required = (_requests.empty() && !_stream->next_layer().is_open());
#endif
        } else {
            //std::cout << "session_client:" << __LINE__ << " : Connection required ? " << _requests.empty() << " && " << !_socket.is_open() << std::endl;
            connection_required = (_requests.empty() && !_socket.is_open());
        }
        //std::cout << "session_client:" << __LINE__ << " : Start a request, with new connection: " << connection_required << std::endl;
        _requests.push_back(req_ctx);

        if (connection_required) {
            do_resolve();
        }

        if (_pending_request) {
            //std::cout << "session_client:" << __LINE__ << " : There is a waiting connection or read ack, nothing to do to rearm" << std::endl;
        } else {
            //std::cout << "session_client:" << __LINE__ << " : No waiting connection ack or read ack, we must rearm" << std::endl;
            do_write();
        }
    }

    void do_resolve()
    {
        //std::cout << "session_client:" << __LINE__ << " : Try to resolve the host" << std::endl;

#if BEAUTY_ENABLE_OPENSSL
        if constexpr(SSL) {
            // A TLS session cannot be used again, even after a clean shutdown.
            // Not assigned: ssl::stream leaks its previous session before Boost 1.90
            _stream.emplace(_strand, *_ssl_context);

            // The certificate must be the one of this host, not only a valid one
            std::string host{(*_requests.begin())->url.host()};
            _stream->set_verify_callback(asio::ssl::host_name_verification(host));

            // Set SNI Hostname (many hosts need this to handshake successfully), never an IP address
            if (!(*_requests.begin())->url.is_ip_address() &&
                !SSL_set_tlsext_host_name(_stream->native_handle(), host.c_str()))
            {
                boost::system::error_code ec{static_cast<int>(::ERR_get_error()),
                                             boost::asio::error::get_ssl_category()};
                return on_error(ec, "set_tlsext_hostname");
            }
        }
#endif
        _pending_request = true;
        _is_connection_reused = false;
        _buffer.clear();

        // Get port or the default one
        auto port_view = (*_requests.begin())->url.port_view();
        if (port_view.empty()) {
            if ((*_requests.begin())->url.is_http()) {
                port_view = "80";
            }
            else if ((*_requests.begin())->url.is_https()) {
                port_view = "443";
            }
        }

        // Look up the domain name
        _resolver.async_resolve(
                (*_requests.begin())->url.host(),
                port_view,
                [me = this->shared_from_this()](const boost::system::error_code& ec,
                                                const asio::ip::tcp::resolver::results_type& results) {
                    me->on_resolve(ec, results);
                });
    }

    void on_resolve(const boost::system::error_code& ec,
            const asio::ip::tcp::resolver::results_type& results)
    {
        //std::cout << "session_client:" << __LINE__ << " : on_resolve" << std::endl;
        if (ec || _requests.front()->too_late) {
            return on_error(ec, "resolve");
        }

        // Make the connection on the IP address we get from a lookup
        if constexpr(SSL) {
#if BEAUTY_ENABLE_OPENSSL
            //std::cout << "session_client:" << __LINE__ << " : Try a ssl connection" << std::endl;
            asio::async_connect(
                _stream->next_layer(),
                results.begin(),
                results.end(),
                [me = this->shared_from_this()](const boost::system::error_code& ec,
#if BOOST_VERSION >= 108700
                const asio::ip::basic_resolver_iterator<asio::ip::tcp>& it
#else
                const asio::ip::tcp::resolver::iterator& it
#endif
                ) {
                    me->on_connect(ec);
                }
            );
#endif
        }
        else {
            //std::cout << "session_client:" << __LINE__ << " : Try a connection" << std::endl;
            asio::async_connect(
                _socket,
                results.begin(),
                results.end(),
                [me = this->shared_from_this()](const boost::system::error_code& ec,
#if BOOST_VERSION >= 108700
                const asio::ip::basic_resolver_iterator<asio::ip::tcp>& it
#else
                const asio::ip::tcp::resolver::iterator& it
#endif
                        ) {
                    me->on_connect(ec);
                }
            );
        }
    }

    void
    on_connect(const boost::system::error_code& ec)
    {
        //std::cout << "session_client:" << __LINE__ << " : on_connect" << std::endl;
        if (ec) {
            return on_error(ec, "connect");
        }

        if constexpr(SSL) {
#if BEAUTY_ENABLE_OPENSSL
            // Perform the SSL handshake
            _stream->async_handshake(
                asio::ssl::stream_base::client,
                [me = this->shared_from_this()](boost::system::error_code ec) {
                    me->on_handshake(ec);
                });
#endif
        }
        else {
            do_write();
        }
    }

    void
    on_handshake(boost::system::error_code ec) {
        if(ec) {
            return on_error(ec, "handshake");
        }

        do_write();
    }

    void
    do_write() {
        //std::cout << "session_client:" << __LINE__ << " :do write" << std::endl;

        if (_requests.empty()) {
            //std::cout << "session_client:" << __LINE__ << " : ... nothing to do" << std::endl;
            _pending_request = false;
            return;
        }

       // The server may have closed the connection since the last response
       if (_is_connection_reused && is_closed_by_server()) {
           abort_connection();
           return do_resolve();
       }

       //std::cout << "session_client:" << __LINE__ << " :start a write" << std::endl;
       _pending_request = true;

       // Send the HTTP request to the remote host
       if constexpr(SSL) {
           beast::http::async_write(*_stream, (*_requests.begin())->request,
               asio::bind_executor(_strand,
                       [me = this->shared_from_this()](boost::system::error_code ec,
                               std::size_t bytes_transferred) {
                           me->on_write(ec, bytes_transferred);
                        })
            );
       }
       else {
           beast::http::async_write(_socket, (*_requests.begin())->request,
               asio::bind_executor(_strand,
                       [me = this->shared_from_this()](boost::system::error_code ec,
                               std::size_t bytes_transferred) {
                           me->on_write(ec, bytes_transferred);
                        })
            );
       }
    }

    void
    on_write(boost::system::error_code ec, std::size_t)
    {
        //std::cout << "session_client:" << __LINE__ << " : on_write" << std::endl;
        if (ec) {
            if (can_send_again()) {
                return do_resolve();
            }
            return on_error(ec, "write");
        }

        do_read();
    }

    void
    do_read()
    {
        // Receive the HTTP response
        if constexpr(SSL) {
            beast::http::async_read(*_stream, _buffer, *(*_requests.begin())->response,
                    asio::bind_executor(_strand,
                        [me = this->shared_from_this()](boost::system::error_code ec,
                                std::size_t bytes_transferred) {
                    me->on_read(ec);
                })
            );
        }
        else {
            beast::http::async_read(_socket, _buffer, *(*_requests.begin())->response,
                    asio::bind_executor(_strand,
                        [me = this->shared_from_this()](boost::system::error_code ec,
                                std::size_t bytes_transferred) {
                    me->on_read(ec);
                })
            );
        }
    }

    void
    on_read(boost::system::error_code ec)
    {
        //std::cout << "session_client:" << __LINE__ << " : on_read" << std::endl;

        auto req_ctx = *_requests.begin();

        if (ec || req_ctx->too_late) {
            if (ec && can_send_again()) {
                // The server closed the connection, like a keep alive one
                //std::cout << "session_client:" << __LINE__ << " : on_read - end of stream detected, trying to reconnect" << std::endl;

                // Try to reconnect
                do_resolve();

                return;
            }
            else {
                return on_error(ec, "read");
            }
        }

        // The final response comes after the interim ones (1xx), except when switching protocols.
        // The numeric status also covers the codes unknown to Beast.
        const auto& response = req_ctx->response->get();
        const bool is_informational =
                beast::http::to_status_class(response.result_int()) == beast::http::status_class::informational;
        if (is_informational && response.result() != beast::http::status::switching_protocols) {
            req_ctx->reset_response();
            return do_read();
        }

        _requests.pop_front();
        _pending_request = false;
        _is_connection_reused = true;

        req_ctx->timer.cancel(); // will call on_timer with operator_cancelled

        // The server closes the connection after this response (Connection: close)
        const bool connection_closed = !req_ctx->response->keep_alive();

        // Complete the request only once
        if (!req_ctx->too_late.exchange(true)) {
            if (req_ctx->cb) {
                _response = req_ctx->response->release();
                try {
                    req_ctx->cb(ec, std::move(_response));
                }
                catch (...) {
                    start_next_request(connection_closed);
                    throw;
                }
                req_ctx->cb = nullptr;
            }
            else {
                _response = req_ctx->response->release();
            }
        }

        start_next_request(connection_closed);
    }

    void
    start_next_request(bool connection_closed)
    {
        // Do not reuse a connection closed by the server: the next request reconnects
        if (connection_closed) {
            close_connection();

            if (!_requests.empty()) {
                do_resolve();
            }
            return;
        }

        do_write();
    }

    void
    on_timer(boost::system::error_code ec, std::shared_ptr<request_context> req_ctx)
    {
        //std::cout << "session_client:" << __LINE__ << " : on_timer" << std::endl;
        if (!ec && !req_ctx->too_late) {
            if (req_ctx == _requests.front()) {
                // End its current operation, on_error() then starts the next request
                _resolver.cancel();
                abort_connection();
            }
            else {
                // Still waiting, it must not be sent
                _requests.erase(std::find(_requests.begin(), _requests.end(), req_ctx));
            }

            fail(*req_ctx, boost::system::error_code(boost::system::errc::timed_out,
                    boost::system::system_category()),
                    "timeout");
        }
    }

    beauty::response& response() { return _response; }

private:
    // Serializes all the session operations: used by the resolver, the socket and the timers
    asio::strand<asio::io_context::executor_type> _strand;
    asio::ip::tcp::resolver _resolver;
    asio::ip::tcp::socket   _socket;
#if BEAUTY_ENABLE_OPENSSL
    asio::ssl::context*     _ssl_context{nullptr};
#endif
    std::optional<stream_type> _stream; // One TLS session by connection

    beast::flat_buffer      _buffer;

    // Synchronous response
    beauty::response        _response;

    // Asynchronous request - wait for connection
    std::deque<std::shared_ptr<request_context>> _requests;
    std::atomic_bool        _pending_request{false};
    bool                    _is_connection_reused{false}; // Has already received a response

private:
    // Nothing is expected from the server between two requests: only the end of the connection
    bool is_closed_by_server() {
        const auto peek = [](auto& socket) {
            boost::system::error_code ec;
            char received = 0;
            socket.non_blocking(true, ec);
            socket.receive(asio::buffer(&received, sizeof(received)), asio::socket_base::message_peek, ec);

            return ec;
        };

        if constexpr(SSL) {
#if BEAUTY_ENABLE_OPENSSL
            return peek(_stream->next_layer()) != asio::error::would_block;
#endif
        }
        else {
            return peek(_socket) != asio::error::would_block;
        }
    }

    // The current request failed. Only on a reused connection, closed by the server without any
    // response: a server closing a new one would be retried forever.
    bool can_send_again() const {
        const auto& req_ctx = *_requests.front();
        if (!_is_connection_reused || req_ctx.too_late || req_ctx.response->got_some()) {
            return false;
        }

        // The server may have handled the request: the other methods would be executed twice
        switch (req_ctx.request.method()) {
        case beast::http::verb::get:
        case beast::http::verb::head:
        case beast::http::verb::put:
        case beast::http::verb::delete_:
        case beast::http::verb::options:
        case beast::http::verb::trace:
            return true;
        default:
            return false;
        }
    }

    void close_connection() {
        // Gracefully close the socket
        boost::system::error_code ec;
        if constexpr(SSL) {
#if BEAUTY_ENABLE_OPENSSL
            // Tell the server, but never wait for its answer: it may not come
            _stream->lowest_layer().non_blocking(true, ec);
            _stream->shutdown(ec);
            _stream->lowest_layer().close(ec);
#endif
        }
        else {
            _socket.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
            _socket.close(ec);
        }
    }

    // Close the socket without waiting for the server
    void abort_connection() {
        boost::system::error_code ec;
        if constexpr(SSL) {
#if BEAUTY_ENABLE_OPENSSL
            _stream->lowest_layer().close(ec);
#endif
        }
        else {
            _socket.close(ec);
        }
    }

    // The current request failed: go on with the next one, on a new connection
    void on_error(boost::system::error_code ec, const char* msg) {
        const auto req_ctx = _requests.front();
        _requests.pop_front();
        _pending_request = false;
        req_ctx->timer.cancel(); // will call on_timer with operator_cancelled

        abort_connection();
        if (!_requests.empty()) {
            do_resolve();
        }

        fail(*req_ctx, ec, msg);
    }

    void fail(request_context& req_ctx, boost::system::error_code ec, const char* msg /* not used */) {
        // Complete the request only once: its timeout may have completed it before
        if (req_ctx.too_late.exchange(true)) {
            return;
        }

        if (req_ctx.cb) {
            //std::cout << "session_client:" << __LINE__ << " : !!! FAILED !!! " << ec << " with " << msg << std::endl;
            req_ctx.cb(ec, {});
            req_ctx.cb = nullptr;
        } else {
            throw boost::system::system_error(ec);
        }
    }
};

}
