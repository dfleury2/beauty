#pragma once

#include <beauty/version.hpp>
#include <beauty/utils.hpp>
#include <beauty/websocket_context.hpp>

#include <boost/beast.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/asio.hpp>

#if BEAUTY_ENABLE_OPENSSL
#include <boost/asio/ssl.hpp>
#include <boost/beast/websocket/ssl.hpp>
#endif

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <deque>
#include <type_traits>
#include <utility>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace beauty {

// --------------------------------------------------------------------------
// Handles a WebSocket client connection, over a TCP or a TLS stream.
// Used for one connection only: another one needs a new client
// --------------------------------------------------------------------------
template<class Stream>
class basic_websocket_client : public std::enable_shared_from_this<basic_websocket_client<Stream>> {
public:
    // A TLS stream also needs its asio::ssl::context
    template<class... StreamArgs>
    basic_websocket_client(asio::io_context& ioc, url&& url, ws_handler&& handler, StreamArgs&&... stream_args) :
            _websocket(asio::make_strand(ioc), std::forward<StreamArgs>(stream_args)...),
            _resolver(_websocket.get_executor()),
            _connection_timer(_websocket.get_executor()),
            _url(std::move(url)),
            _ws_handler(std::move(handler))
    {}

    ~basic_websocket_client()
    {
        if (_websocket.is_open()) {
            // Tell the server, but never wait for its answer: it may not come
            boost::system::error_code ec;
            beast::get_lowest_layer(_websocket).socket().non_blocking(true, ec);
            _websocket.close(beast::websocket::close_code::normal, ec);
        }
    }

    void run()
    {
        // Get port or the default one
        auto port_view = _url.port_view();
        if (port_view.empty()) {
            port_view = is_ssl ? "443" : "80";
        }

        // For the name resolution and the TCP connection, the next steps have their own timeouts
        _connection_timer.expires_after(_timeouts.handshake_timeout);
        _connection_timer.async_wait([me = this->shared_from_this()](auto ec) {
            if (!ec && me->_status == status::connecting) {
                me->fail(asio::error::timed_out, "connect");
            }
        });

        _resolver.async_resolve(
                _url.host(),
                port_view,
                [me = this->shared_from_this()](auto ec, auto&& results) {
                    me->on_resolve(ec, results);
                });
    }

    void send(std::string&& msg, bool binary_mode = false) {
        beast::net::post(
                _websocket.get_executor(),
                [me = this->shared_from_this(), str = std::move(msg), binary_mode]() mutable {
                    me->do_write(std::move(str), binary_mode);
                });
    }

    // Send the waiting messages, then close the connection: on_disconnect is called at the end
    void close() {
        _is_close_requested = true;
        beast::net::post(
                _websocket.get_executor(),
                [me = this->shared_from_this()] { me->do_close(); });
    }

    // Before run(): the connection is closed when the server is silent for too long.
    // handshake_timeout is also the one of the name resolution with the TCP connection.
    using timeout_settings = beast::websocket::stream_base::timeout;
    [[nodiscard]] const timeout_settings& timeouts() const { return _timeouts; }
    void timeouts(const timeout_settings& settings) { _timeouts = settings; }

    [[nodiscard]] const beauty::url& target_url() const { return _url; }
    [[nodiscard]] const ws_handler& handler() const { return _ws_handler; }

    // Closed, or soon: another client can already be used
    [[nodiscard]] bool is_ended() const { return is_closed() || _is_close_requested; }

private:
    enum class status { connecting, connected, closed };

    [[nodiscard]] bool is_closed() const { return _status == status::closed; }

    // Nothing else to send, the server has been told of the end of the connection
    [[nodiscard]] bool is_close_sent() const
    {
        return _is_closing && _status == status::connected && _queue.empty();
    }

    static constexpr bool is_ssl = !std::is_same_v<Stream, beast::tcp_stream>;

    void on_resolve(beast::error_code ec, asio::ip::tcp::resolver::results_type results) {
        if (ec) {
            return fail(ec, "resolve");
        }

        // The timeout cannot interrupt the resolution
        if (is_closed()) {
            return;
        }

        // Make the connection on the IP address we get from a lookup
        beast::get_lowest_layer(_websocket).async_connect(
                results,
                [me = this->shared_from_this()](auto ec, const asio::ip::tcp::resolver::results_type::endpoint_type&) {
                    me->on_connect(ec);
                });
    }

    void on_connect(beast::error_code ec) {
        if (ec) {
            return fail(ec, "connect");
        }
        _connection_timer.cancel();

        if constexpr(is_ssl) {
            this->do_ssl_handshake();
        } else {
            do_handshake();
        }
    }

#if BEAUTY_ENABLE_OPENSSL
    void do_ssl_handshake() {
        constexpr auto timeout = std::chrono::seconds(30); // As the websocket handshake
        auto& stream = _websocket.next_layer();

        // The certificate must be the one of this host, not only a valid one
        const auto host = _url.host();
        stream.set_verify_callback(asio::ssl::host_name_verification(host));

        // Set SNI Hostname (many hosts need this to handshake successfully), never an IP address
        if (!_url.is_ip_address() && !SSL_set_tlsext_host_name(stream.native_handle(), host.c_str())) {
            const beast::error_code ec{static_cast<int>(::ERR_get_error()), asio::error::get_ssl_category()};
            return fail(ec, "set_tlsext_hostname");
        }

        beast::get_lowest_layer(_websocket).expires_after(timeout);
        stream.async_handshake(
                asio::ssl::stream_base::client,
                [me = this->shared_from_this()](auto ec) {
                    me->on_ssl_handshake(ec);
                });
    }

    void on_ssl_handshake(beast::error_code ec) {
        if (ec) {
            return fail(ec, "ssl handshake");
        }

        // The websocket stream has its own timeouts
        beast::get_lowest_layer(_websocket).expires_never();

        do_handshake();
    }
#endif

    void do_handshake() {
        beast::error_code ec;
        const auto& socket = beast::get_lowest_layer(_websocket).socket();

        //_ws_context.ws_session = shared_from_this();
        // The peer may already have reset the connection: do not throw
        _ws_context.remote_endpoint = socket.remote_endpoint(ec);
        if (!ec) {
            _ws_context.local_endpoint = socket.local_endpoint(ec);
        }
        if (ec) {
            return fail(ec, "endpoint");
        }
        _ws_context.target = _url.path() + _url.query();
        _ws_context.route_path = _url.path();
        //_ws_context.attributes = _url.query();
        //std::cout << "websocket_client: " << _ws_context.uuid << " - on connect" << std::endl;

        _websocket.set_option(_timeouts);

        _websocket.set_option(beast::websocket::stream_base::decorator(
            [authorization = _url.authorization_header()](beast::websocket::request_type& req) {
                if (!authorization.empty()) {
                    req.set(beast::http::field::authorization, authorization);
                }
            }));

        // Update the host_ string. This will provide the value of the
        // Host HTTP header during the WebSocket handshake.
        // See https://tools.ietf.org/html/rfc7230#section-5.4
        const auto host = _url.host_header();

        // Perform the websocket handshake
        _websocket.async_handshake(host, _ws_context.target,
                [me = this->shared_from_this()](auto ec) {
                    me->on_handshake(ec);
                });
    }

    void on_handshake(beast::error_code ec)
    {
        //std::cout << "websocket_client: " << _ws_context.uuid << " - on handshake" << std::endl;
        if (ec) {
            return fail(ec, "handshake");
        }

        _status = status::connected;
        _ws_context.uuid = make_uuid(); // From now on, on_disconnect is called at the end
        call_user([this] { _ws_handler.on_connect(_ws_context); });

        // The messages sent during the connection
        if (!_queue.empty()) {
            write_next();
        }
        else if (_is_closing) {
            close_websocket();
        }

        do_read();
    }

    void do_read()
    {
        //std::cout << "websocket_client: " << _ws_context.uuid << " - do read" << std::endl;
        _websocket.async_read(
                _buffer,
                [me = this->shared_from_this()](auto ec, std::size_t size) {
                    me->on_read(ec, size);
                });
    }

    void on_read(beast::error_code ec, std::size_t)
    {
        //std::cout << "websocket_client: " << _ws_context.uuid << " - on read" << std::endl;
        if (ec == beast::websocket::error::closed) {
            close_socket();
            return disconnect();
        }

        if (ec) {
            return fail(ec, "read");
        }

        call_user([this] {
            _ws_handler.on_receive(_ws_context, static_cast<const char*>(_buffer.cdata().data()), _buffer.size(), _websocket.got_text());
        });
        _buffer.consume(_buffer.size());

        do_read();
    }

    void do_write(std::string&& str, bool binary_mode)
    {
        // The message is lost
        if (is_closed() || _is_closing) {
            return _ws_handler.on_error(asio::error::not_connected, "write");
        }

        message msg;
        msg.buffer = std::move(str);
        msg.binary_mode = binary_mode;
        _queue.push_back(std::move(msg));

        // Wait for the connection, or for the end of the current message
        if (_status == status::connecting || _queue.size() > 1) {
            return;
        }

        write_next();
    }

    void write_next()
    {
        _websocket.binary(_queue.front().binary_mode);

        _websocket.async_write(
                beast::net::buffer(_queue.front().buffer),
                [me = this->shared_from_this()](auto ec, std::size_t size) {
                    me->on_write(ec, size);
                });
    }

    void on_write(beast::error_code ec, std::size_t)
    {
        //std::cout << "websocket_client: " << _ws_context.uuid << " - on write" << std::endl;
        if (ec) {
            return fail(ec, "write");
        }

        _queue.pop_front();

        if (!_queue.empty()) {
            write_next();
        }
        else if (_is_closing) {
            close_websocket();
        }
    }

    void do_close()
    {
        if (is_closed() || _is_closing) {
            return;
        }
        _is_closing = true;

        // Otherwise after the connection, or after the last message
        if (_status == status::connected && _queue.empty()) {
            close_websocket();
        }
    }

    // Beast closes the connection if the server does not answer in time
    void close_websocket()
    {
        _websocket.async_close(
                beast::websocket::close_code::normal,
                [me = this->shared_from_this()](auto ec) {
                    me->fail(ec, "close");
                });
    }

    void
    fail(boost::system::error_code ec, const char* what)
    {
        // The first error ends the other operations: they fail too
        if (is_closed()) {
            return;
        }

        // The end of a connection closed by the user is not an error
        const bool is_error = !is_close_sent();

        // Before the callbacks: they may connect again
        close_socket();

        if (is_error) {
            call_user([&] { _ws_handler.on_error(ec, what); });
        }
        disconnect();
    }

    void close_socket()
    {
        _status = status::closed;
        _connection_timer.cancel();
        beast::get_lowest_layer(_websocket).close();
    }

    // An exception of the user ends the connection: nothing would be received anymore
    template<class Callback>
    void call_user(Callback&& callback)
    {
        try {
            callback();
        }
        catch (...) {
            close_socket();
            disconnect();
            throw;
        }
    }

    // Notify the user, only once
    void disconnect()
    {
        if (!_ws_context.uuid.empty()) {
            _ws_handler.on_disconnect(_ws_context);
        }

        _ws_context.uuid.clear();
    }

private:
    beast::websocket::stream<Stream> _websocket;
    asio::ip::tcp::tcp::resolver _resolver; // On the strand of the websocket
    asio::steady_timer _connection_timer;   // On the same strand
    std::atomic<status> _status{status::connecting};
    std::atomic<bool> _is_close_requested{false};
    bool _is_closing{false}; // On the strand: after the messages sent before close()
    beast::flat_buffer _buffer;
    url _url;
    ws_handler _ws_handler;
    ws_context _ws_context;
    // The client settings of Beast have no pings: a cut network would never be detected
    timeout_settings _timeouts{timeout_settings::suggested(beast::role_type::server)};

    struct message {
        std::string buffer;
        bool binary_mode{false};
    };

    std::deque<message> _queue;
};

using websocket_client = basic_websocket_client<beast::tcp_stream>;
#if BEAUTY_ENABLE_OPENSSL
using websocket_client_ssl = basic_websocket_client<asio::ssl::stream<beast::tcp_stream>>;
#endif

}
