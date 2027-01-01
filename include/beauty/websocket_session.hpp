#pragma once

#include <beauty/version.hpp>
#include <beauty/utils.hpp>
#include <beauty/connections.hpp>
#include <beauty/route.hpp>
#include <beauty/websocket_context.hpp>

#include <boost/beast.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/asio.hpp>

#if BEAUTY_ENABLE_OPENSSL
#include <boost/beast/websocket/ssl.hpp>
#endif

#include <exception>
#include <iostream>
#include <memory>
#include <deque>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace beauty {

// --------------------------------------------------------------------------
// WebSocket server connection, as seen by the user callbacks
// --------------------------------------------------------------------------
class websocket_session {
public:
    virtual ~websocket_session() = default;

    virtual void send(std::string&& msg, bool binary_mode = false) = 0;

    // Send the waiting messages, then close the connection. on_disconnect is called at the end,
    // without on_error. Not pure: the existing derived classes do not have it.
    virtual void close() {}
};

// --------------------------------------------------------------------------
// Handles a WebSocket server connection, over a TCP socket or a TLS stream
// --------------------------------------------------------------------------
template<class Stream>
class basic_websocket_session :
        public websocket_session,
        public connection,
        public std::enable_shared_from_this<basic_websocket_session<Stream>> {
public:
    // The stream executor must be a strand: it serializes all the session operations
    explicit basic_websocket_session(Stream&& stream, const beauty::route& route,
            std::size_t queue_limit = default_ws_queue_limit) :
            _websocket(std::move(stream)),
            _route(route),
            _queue_limit(queue_limit)
    {}

    ~basic_websocket_session() override
    {
        disconnect();
    }

    // Close the connection, the route must not be used anymore
    void abandon() override
    {
        disconnect();
        _abandoned = true;

        boost::system::error_code ec;
        tcp_socket(beast::get_lowest_layer(_websocket)).close(ec);
    }

    void run(const beauty::request& req)
    {
        // The peer may have reset the connection before the WebSocket
        // handshake starts. Do not let endpoint lookup throw through
        // io_context::run().
        boost::system::error_code ec;
        auto& socket = tcp_socket(beast::get_lowest_layer(_websocket));
        _ws_context.remote_endpoint = socket.remote_endpoint(ec);
        if (ec) {
            return fail(ec, "remote_endpoint");
        }
        _ws_context.local_endpoint = socket.local_endpoint(ec);
        if (ec) {
            return fail(ec, "local_endpoint");
        }
        _ws_context.target = std::string{req.target()};
        _ws_context.route_path = _route.path();
        _ws_context.attributes = req.get_attributes();

        _websocket.set_option(
                beast::websocket::stream_base::timeout::suggested(
                        beast::role_type::server));

        _websocket.set_option(beast::websocket::stream_base::decorator(
            [](beast::websocket::response_type& res) {
                res.set(beast::http::field::server, std::string(BEAUTY_PROJECT_VERSION) +" beauty websocket");
            }));

        _websocket.async_accept(
                req,
                [me = this->shared_from_this()](auto ec) {
                    me->on_accept(ec);
                });
    }

    void send(std::string&& msg, bool binary_mode = false) override {
        beast::net::post(
                _websocket.get_executor(),
                [me = this->shared_from_this(), str = std::move(msg), binary_mode]() mutable {
                    me->do_write(std::move(str), binary_mode);
                });
    }

    void close() override {
        beast::net::post(
                _websocket.get_executor(),
                [me = this->shared_from_this()] { me->do_close(); });
    }

private:
    beast::websocket::stream<Stream> _websocket;
    beast::flat_buffer _buffer;
    const beauty::route& _route;
    ws_context  _ws_context;
    bool        _abandoned{false}; // The route may be destroyed

    struct message {
        std::string buffer;
        bool binary_mode{false};
    };

    // Only accessed from the stream strand
    std::deque<message> _queue;   // The first message is being sent, the other ones are waiting
    std::size_t _waiting_size{0}; // In bytes, without the message being sent
    const std::size_t _queue_limit;
    bool _is_closing{false}; // No more message after the waiting ones

private:
    static asio::ip::tcp::socket& tcp_socket(asio::ip::tcp::socket& socket) { return socket; }
    static asio::ip::tcp::socket& tcp_socket(beast::tcp_stream& stream) { return stream.socket(); }

    // False once abandoned, even if a handler was already waiting to be run
    [[nodiscard]] bool is_open() { return tcp_socket(beast::get_lowest_layer(_websocket)).is_open(); }

    void fail(boost::system::error_code ec, const char* what)
    {
        beauty::fail(ec, what);

        if (!_abandoned) {
            _route.error(ec, what);
        }
    }

    // Notify the user, only once
    void disconnect()
    {
        if (_ws_context.uuid.empty()) {
            return;
        }

        // Called by the destructors: an exception would stop the program
        try {
            _route.disconnect(_ws_context);
        }
        catch (const std::exception& ex) {
            std::cerr << "on_disconnect " << _ws_context.route_path << ": " << ex.what() << "\n";
        }
        catch (...) {
            std::cerr << "on_disconnect " << _ws_context.route_path << ": unknown exception\n";
        }
        _ws_context.uuid.clear();
    }

    void on_accept(beast::error_code ec)
    {
        if (ec) {
            return fail(ec, "accept");
        }

        if (!is_open()) {
            return;
        }

        _ws_context.ws_session = this->shared_from_this();
        _ws_context.uuid = make_uuid();
        //std::cout << "websocket_session: " << _ws_context.uuid << " - on accept" << std::endl;

        _route.connect(_ws_context);

        do_read();
    }

    void do_read()
    {
        //std::cout << "websocket_session: " << _ws_context.uuid << " - do read" << std::endl;

        _websocket.async_read(
                _buffer,
                [me = this->shared_from_this()](auto ec, std::size_t size) {
                    me->on_read(ec, size);
                });
    }

    void on_read(beast::error_code ec, std::size_t)
    {
        //std::cout << "websocket_session: " << _ws_context.uuid << " - on read" << std::endl;
        if (ec == beast::websocket::error::closed)
            return;

        // The end of a connection closed by the user is not an error
        if (ec && _is_closing && _queue.empty()) {
            return;
        }

        if (ec) {
            return fail(ec, "read");
        }

        if (!is_open()) {
            return;
        }

        _route.receive(_ws_context, static_cast<const char*>(_buffer.cdata().data()), _buffer.size(), _websocket.got_text());
        _buffer.consume(_buffer.size());

        do_read();
    }

    void do_write(std::string&& str, bool binary_mode)
    {
        if (!is_open() || _is_closing) {
            return;
        }

        // Wait for the end of the current message, unless the client is too slow
        if (!_queue.empty()) {
            _waiting_size += str.size();
            if (_waiting_size > _queue_limit) {
                return on_queue_overflow();
            }
        }

        message msg;
        msg.buffer = std::move(str);
        msg.binary_mode = binary_mode;
        _queue.push_back(std::move(msg));

        // Are we already writing?
        if(_queue.size() > 1) {
            return;
        }

        // We are not currently writing, so send this immediately
        _websocket.binary(_queue.front().binary_mode);

        _websocket.async_write(
                beast::net::buffer(_queue.front().buffer),
                [me = this->shared_from_this()](auto ec, std::size_t size) {
                    me->on_write(ec, size);
                });
    }

    void on_queue_overflow()
    {
        fail(asio::error::no_buffer_space, "write queue");
        abandon();
    }

    void on_write(beast::error_code ec, std::size_t)
    {
        //std::cout << "websocket_session: " << _ws_context.uuid << " - on write" << std::endl;
        if (ec) {
            return fail(ec, "write");
        }

        _queue.pop_front();

        if (!_queue.empty()) {
            _waiting_size -= _queue.front().buffer.size();
            _websocket.binary(_queue.front().binary_mode);

            _websocket.async_write(
                    beast::net::buffer(_queue.front().buffer),
                    [me = this->shared_from_this()](auto ec, std::size_t size) {
                        me->on_write(ec, size);
                    });
        }
        else if (_is_closing) {
            close_websocket();
        }
    }

    void do_close()
    {
        if (!is_open() || _is_closing) {
            return;
        }
        _is_closing = true;

        // Otherwise after the last message
        if (_queue.empty()) {
            close_websocket();
        }
    }

    // Beast closes the connection if the client does not answer in time
    void close_websocket()
    {
        _websocket.async_close(
                beast::websocket::close_code::normal,
                [me = this->shared_from_this()](auto /* ec */) {}); // Disconnected once destroyed
    }
};

}
