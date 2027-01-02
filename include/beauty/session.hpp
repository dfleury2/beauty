#pragma once

#include <beauty/router.hpp>
#include <beauty/version.hpp>
#include <beauty/url.hpp>
#include <beauty/utils.hpp>
#include <beauty/exception.hpp>
#include <beauty/websocket_session.hpp>

#include <boost/beast.hpp>
#include <boost/asio.hpp>

#if BEAUTY_ENABLE_OPENSSL
#include <boost/asio/ssl.hpp>
#include <boost/asio/ssl/stream.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <iostream>
#include <string>
#include <string_view>
#include <memory>
#include <optional>
#include <type_traits>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace beauty {

// --------------------------------------------------------------------------
// Handles an HTTP/S server connection
//---------------------------------------------------------------------------
template<bool SSL>
class session : public connection, public std::enable_shared_from_this<session<SSL>>
{
public:
    using stream_type = std::conditional_t<SSL,
            asio::ssl::stream<beast::tcp_stream>,
            void*>;
    // The TLS stream owns its socket, to be transferred as a whole to a WebSocket session
    using socket_type = std::conditional_t<SSL,
            beast::tcp_stream&,
            beast::tcp_stream>;

public:
    // The socket executor must be a strand: it serializes all the session operations
    template<bool U = SSL, typename std::enable_if_t<!U, int> = 0>
    session(asio::ip::tcp::socket&& socket, const beauty::router& router) :
          _socket(std::move(socket)),
          _router(router)
    {}

#if BEAUTY_ENABLE_OPENSSL
    template<bool U = SSL, typename std::enable_if_t<U, int> = 0>
    session(asio::ip::tcp::socket&& socket, const beauty::router& router, asio::ssl::context& ctx) :
          _stream(beast::tcp_stream(std::move(socket)), ctx),
          _socket(_stream.next_layer()),
          _router(router)
    {}
#endif

    // Start the asynchronous operation
    void run()
    {
        // Too many connections: accepted then closed, not to keep the client waiting
        if (!_router.connections().add(this->shared_from_this(), _router.max_connections())) {
            return abandon();
        }

        if constexpr(SSL) {
#if BEAUTY_ENABLE_OPENSSL
            // Perform the SSL handshake
            _socket.expires_after(_router.timeout());
            _stream.async_handshake(
                asio::ssl::stream_base::server,
                [me = this->shared_from_this()](auto ec) {
                    me->on_ssl_handshake(ec);
                });
#endif
        } else {
            do_read();
        }
    }

    void on_ssl_handshake(boost::system::error_code ec)
    {
        if(ec) {
            return fail(ec, "failed handshake");
        }

        do_read();
    }

    // Close the connection, the router must not be used anymore
    void abandon() override
    {
        boost::system::error_code ec;
        _socket.socket().close(ec);
    }

    void do_read()
    {
        if (!is_open()) {
            return;
        }

        //std::cout << "session: do read" << std::endl;
        // Make a new request_parser before reading
        _request_parser = std::make_unique<beast::http::request_parser<beast::http::string_body>>();
        _request_parser->body_limit(boost::none); // Depends on the route, set once the header is read

        // For the whole header, whatever the number of reads: Beast closes the socket afterwards
        _socket.expires_after(_router.timeout());

        // Read the request header (only if on _stream/_socket)
        if constexpr(SSL) {
            beast::http::async_read_header(_stream, _buffer, *_request_parser,
                [me = this->shared_from_this()](auto ec, auto bytes_transferred) {
                    me->on_read_header(ec, bytes_transferred);
                });
        } else {
            beast::http::async_read_header(_socket, _buffer, *_request_parser,
                [me = this->shared_from_this()](auto ec, auto bytes_transferred) {
                    me->on_read_header(ec, bytes_transferred);
                });
        }
    }

    void on_read_header(boost::system::error_code ec, std::size_t /* bytes_transferred */ )
    {
        // This means they closed the connection
        if (ec == beast::http::error::end_of_stream) {
            return do_close();
        }

        // The same without the end of the TLS session, but not in the middle of a request
        if (is_tls_truncated(ec) && !_request_parser->got_some()) {
            return;
        }

        // Usually a keep-alive connection which is not used anymore
        if (ec == beast::error::timeout) {
            return;
        }

        if (is_malformed(ec)) {
            fail(ec, "read header");
            return refuse("Malformed request");
        }

        if (ec) {
            return fail(ec, "read header");
        }

        if (!is_open()) {
            return;
        }

        // Exactly one Host header is required, unknown before HTTP/1.1
        constexpr unsigned http_1_1 = 11;
        auto& header = _request_parser->get();
        if (header.version() >= http_1_1 && header.count(beast::http::field::host) != 1) {
            return refuse("One Host header is required");
        }

        if (!remove_host_from_target(header)) {
            return refuse("Invalid target");
        }

        const std::string_view target{header.target().data(), header.target().size()};
        _body_timeout = _router.timeout(header.method(), target);

        // Apply the body limit of the route, only when a body is expected
        if (!_request_parser->is_done()) {
            const auto body_limit = _router.body_limit(header.method(), target);
            _request_parser->body_limit(body_limit);

            // Beast checks the announced size only while parsing the header
            const auto announced_size = _request_parser->content_length();
            if (announced_size && *announced_size > body_limit) {
                return fail(beast::http::error::body_limit, "read");
            }

            // The client waits for this answer before sending its body, unknown before HTTP/1.1
            if (header.version() >= http_1_1
                    && beast::iequals(header[beast::http::field::expect], "100-continue")) {
                return do_write_continue();
            }
        }

        do_read_body();
    }

    void do_write_continue()
    {
        static constexpr std::string_view interim_response = "HTTP/1.1 100 Continue\r\n\r\n";

        _socket.expires_after(_body_timeout);

        // Send the interim response (only if on _stream/_socket)
        if constexpr(SSL) {
            asio::async_write(_stream, asio::buffer(interim_response),
                [me = this->shared_from_this()](auto ec, auto /* bytes_transferred */) {
                    me->on_write_continue(ec);
                });
        } else {
            asio::async_write(_socket, asio::buffer(interim_response),
                [me = this->shared_from_this()](auto ec, auto /* bytes_transferred */) {
                    me->on_write_continue(ec);
                });
        }
    }

    void on_write_continue(boost::system::error_code ec)
    {
        if (ec) {
            return fail(ec, "write continue");
        }

        if (!is_open()) {
            return;
        }

        do_read_body();
    }

    void do_read_body()
    {
        if (_request_parser->is_done()) {
            return on_read({}, 0);
        }

        // A large body may take time, as long as the client keeps sending it
        _socket.expires_after(_body_timeout);

        // Read the next part of the request (only if on _stream/_socket)
        if constexpr(SSL) {
            beast::http::async_read_some(_stream, _buffer, *_request_parser,
                [me = this->shared_from_this()](auto ec, auto bytes_transferred) {
                    me->on_read(ec, bytes_transferred);
                });
        } else {
            beast::http::async_read_some(_socket, _buffer, *_request_parser,
                [me = this->shared_from_this()](auto ec, auto bytes_transferred) {
                    me->on_read(ec, bytes_transferred);
                });
        }
    }

    void on_read(boost::system::error_code ec, std::size_t /* bytes_transferred */ )
    {
        //std::cout << "session: on read" << std::endl;

        // This means they closed the connection
        if (ec == beast::http::error::end_of_stream) {
            return do_close();
        }

        if (is_malformed(ec)) {
            fail(ec, "read");
            return refuse("Malformed request");
        }

        if (ec) {
            return fail(ec, "read");
        }

        if (!is_open()) {
            return;
        }

        if (!_request_parser->is_done()) {
            return do_read_body();
        }

        // Send the response
        auto response = handle_request();

        if (response) { // Probably not a WebSocket request
            if (!response->is_postponed()) {
                do_write(response);
            }
            else {
                _postponed_response = response; // Until on_response_done()
            }
        }
    }

    // Nothing else can be read from this connection: it is closed after the response
    void refuse(const char* message)
    {
        if (!is_open()) {
            return;
        }

        _request = _request_parser->release();
        _body_timeout = _router.timeout();

        const auto response = helper::bad_request(_request, message);
        response->keep_alive(false);
        do_write(response);
    }

    // Always run after the end of the route, even if the response was completed before
    void on_response_done(const std::shared_ptr<response>& response)
    {
        // Not postponed, already sent, or replaced by an error
        if (_postponed_response != response) {
            return;
        }
        _postponed_response.reset();

        do_write(response);
    }

    void do_write(const std::shared_ptr<response>& response)
    {
        //std::cout << "session: do write" << std::endl;
        // A value coming from the client could add other headers
        if (has_line_break_in_headers(*response)) {
            constexpr auto message = "Line break in a response header";
            std::cerr << _request.method_string() << ": " << message << "\n";
            return do_write(helper::server_error(_request, message));
        }

        // Required, unless the route has set its own one
        if (response->count(beast::http::field::date) == 0) {
            response->set(beast::http::field::date, http_date(std::chrono::system_clock::now()));
        }

        // These responses never have a body, nor its size. Beast throws an exception otherwise
        const auto status = response->result();
        if (status == beast::http::status::no_content || status == beast::http::status::not_modified
                || beast::http::to_status_class(status) == beast::http::status_class::informational) {
            response->body().clear();
            response->content_length(boost::none);
        }
        else {
            response->prepare_payload();
        }

        // Only the header is sent for a HEAD request, with the size of the missing body
        if (_request.method() == beast::http::verb::head) {
            response->body().clear();
        }

        _response_serializer.emplace(*response);
        _response_serializer->limit(write_size_limit);
        do_write_some(response);
    }

    void do_write_some(const std::shared_ptr<response>& response)
    {
        // A large response may take time, as long as the client keeps reading it
        _socket.expires_after(_body_timeout);

        // Write the next part of the response
        if constexpr(SSL) {
            beast::http::async_write_some(
                this->_stream,
                *_response_serializer,
                [me = this->shared_from_this(), response](auto ec, auto /* bytes_transferred */) {
                    me->on_write(ec, response);
                }
            );
        } else {
            beast::http::async_write_some(
                this->_socket,
                *_response_serializer,
                [me = this->shared_from_this(), response](auto ec, auto /* bytes_transferred */) {
                    me->on_write(ec, response);
                }
            );
        }
    }

    void on_write(boost::system::error_code ec, const std::shared_ptr<response>& response)
    {
        //std::cout << "session: do write" << std::endl;
        if (ec) {
            return fail(ec, "write");
        }

        if (!_response_serializer->is_done()) {
            return do_write_some(response);
        }

        if (response->need_eof()) {
            // This means we should close the connection, usually because
            // the response indicated the "Connection: close" semantic.
            return do_close();
        }

        // Read another request
        //std::cout << "session: Read another request" << std::endl;
        // Allow staying alive the session in case of postponed response
        do_read();
    }

    void do_close()
    {
        if (!is_open()) {
            return;
        }

        //std::cout << "session: do close, Shutdown the connection" << std::endl;
        if constexpr(SSL) {
            // Perform the SSL shutdown, the client may never answer
            _socket.expires_after(_router.timeout());
            _stream.async_shutdown(
                [me = this->shared_from_this()](auto ec){
                    me->on_ssl_shutdown(ec);
                });
        } else {
            // Send a TCP shutdown
            boost::system::error_code ec;
            _socket.socket().shutdown(asio::ip::tcp::socket::shutdown_send, ec);
            _socket.close();
        }
    }

    void on_ssl_shutdown(boost::system::error_code ec)
    {
        // The response is already sent: the client may close without ending the TLS session
        if (ec && !is_tls_truncated(ec)) {
            return fail(ec, "shutdown");
        }

        if constexpr(SSL) {
            _stream.lowest_layer().close();
        }
    }

private:
    // Size of the parts of a response, the timeout applies to each one
    static constexpr std::size_t write_size_limit = 64 * 1024;

    stream_type _stream = {};
    socket_type _socket;
    beast::flat_buffer  _buffer;
    beauty::request     _request;
    std::unique_ptr<beast::http::request_parser<beast::http::string_body>> _request_parser;
    std::optional<beast::http::response_serializer<beast::http::string_body>> _response_serializer;
    std::chrono::steady_clock::duration _body_timeout{}; // Depends on the route
    std::shared_ptr<response> _postponed_response;
    bool _is_websocket = false;

    const beauty::router& _router;

private:
    std::shared_ptr<response>
    handle_request()
    {
        // Make sure we can handle the method
        _request = _request_parser->release();

        // The peer may have reset the connection after sending its request:
        // use the non-throwing overload, an exception here would escape
        // from io_context::run()
        boost::system::error_code ec;
        auto remote_ep = _socket.socket().remote_endpoint(ec);
        if (ec) {
            fail(ec, "remote_endpoint");
            return nullptr; // No response, the session ends
        }
        _request.remote(std::move(remote_ep));

        _is_websocket = (beast::websocket::is_upgrade(_request));
        //std::cout << "session: handle " << (_is_websocket ? "websocket" : "request") << ", method: " << _request.method_string() << ", target: " << _request.target() << std::endl;

        auto found_method = _router.find(_request.method());
        if (found_method == _router.end()) {
            return no_matching_route();
        }

        // Try to match a route for this request target
        for(auto&& route : found_method->second) {
            if (route.match(_request, _is_websocket)) {
                // Match will update parameters request from the URL
                try {
                    if (_is_websocket) {
                        route.accept(_request); // The user may refuse the connection

                        // Create a websocket session, and transferring ownership.
                        // It has its own timeouts.
                        _socket.expires_never();
                        if constexpr(SSL) {
                            run_websocket(std::make_shared<basic_websocket_session<stream_type>>(
                                std::move(_stream), route, _router.ws_queue_limit()));
                        } else {
                            run_websocket(std::make_shared<basic_websocket_session<socket_type>>(
                                std::move(_socket), route, _router.ws_queue_limit()));
                        }
                        return nullptr;
                     }
                    else {
                        auto res = std::make_shared<response>(beast::http::status::ok, _request.version());
                        res->set(beast::http::field::server, BEAUTY_PROJECT_VERSION);
                        res->keep_alive(_request.keep_alive());

                        // Before the route, which may complete its response at any time
                        res->_session_cb = [me = this->shared_from_this(), weak_res = std::weak_ptr(res)] {
                            asio::post(me->_socket.get_executor(), [me, res = weak_res.lock()] {
                                me->on_response_done(res);
                            });
                        };

                        route.execute(_request, *res); // Call the route user handler

                        return res;
                    }
                }
                catch(const beauty::exception& ex) {
                    return ex.create_response(_request);
                }
                catch(const std::exception& ex) {
                    return handle_exception(route, ex.what());
                }
                catch(...) {
                    return handle_exception(route, "Unknown exception");
                }
            }
        }

        return no_matching_route();
    }

    std::shared_ptr<response>
    no_matching_route() const
    {
        // The methods of the HTTP routes do not matter to open a WebSocket
        const std::string_view target{_request.target().data(), _request.target().size()};
        const auto allowed_methods = _is_websocket ? std::string() : _router.allowed_methods(target);
        if (allowed_methods.empty()) {
            return helper::not_found(_request);
        }

        return helper::method_not_allowed(_request, allowed_methods);
    }

    // Not checked by Beast
    [[nodiscard]] static bool has_line_break_in_headers(const response& sent_response)
    {
        static constexpr auto line_break = "\r\n";

        return std::any_of(sent_response.begin(), sent_response.end(), [](const auto& header) {
            return header.name_string().find_first_of(line_break) != std::string_view::npos
                || header.value().find_first_of(line_break) != std::string_view::npos;
        });
    }

    // Refused by the parser, unless the client has closed the connection during its request
    [[nodiscard]] static bool is_malformed(boost::system::error_code ec)
    {
        const auto& http_category = make_error_code(beast::http::error::partial_message).category();

        return ec.category() == http_category
            && ec != beast::http::error::partial_message
            && ec != beast::http::error::body_limit;
    }

    // The target may be a full url, whose host replaces the Host header. False if it is invalid
    [[nodiscard]] static bool
    remove_host_from_target(beast::http::request<beast::http::string_body>& header)
    {
        const std::string target(header.target());
        const bool is_url = target.find("://") < target.find('/');
        if (!is_url) {
            return true;
        }

        try {
            const beauty::url url(target);
            header.target(url.path() + url.query());
            header.set(beast::http::field::host, url.host_header());
        }
        catch (const std::exception&) {
            return false;
        }

        return true;
    }

    // The peer closed the TCP connection without ending the TLS session
    [[nodiscard]] static bool is_tls_truncated([[maybe_unused]] boost::system::error_code ec)
    {
#if BEAUTY_ENABLE_OPENSSL
        return ec == asio::ssl::error::stream_truncated;
#else
        return false;
#endif
    }

    // False once abandoned, even if a handler was already waiting to be run
    [[nodiscard]] bool is_open() { return _socket.socket().is_open(); }

    template<class WebsocketSession>
    void run_websocket(const std::shared_ptr<WebsocketSession>& websocket_session)
    {
        // Without limit: it replaces this HTTP connection, already accepted
        _router.connections().add(websocket_session);
        websocket_session->run(_request);
    }

    std::shared_ptr<response>
    handle_exception(const beauty::route& route, const char* what) const
    {
        // Without the values sent by the client
        std::cerr << _request.method_string() << " " << route.path() << ": " << what << "\n";

        const char* message = _router.expose_exceptions() ? what : "Internal server error";

        return helper::server_error(_request, message);
    }
};

// --------------------------------------------------------------------------
using session_http = session<false>;

#if BEAUTY_ENABLE_OPENSSL
using session_https = session<true>;
#endif

}
