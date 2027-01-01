#include <beauty/acceptor.hpp>

#include <beauty/session.hpp>
#include <beauty/utils.hpp>

#include <chrono>

namespace beauty {
namespace {
// Leave time for connections to be closed, without looping on a persistent error
constexpr auto accept_retry_delay = std::chrono::milliseconds(100);

// On Windows, reuse_address would let several programs listen on the same port. Elsewhere, it
// only allows to listen again just after the end of the previous server.
#ifdef _WIN32
using bind_option = asio::detail::socket_option::boolean<SOL_SOCKET, SO_EXCLUSIVEADDRUSE>;
#else
using bind_option = asio::socket_base::reuse_address;
#endif
}

//---------------------------------------------------------------------------
acceptor::acceptor(
    application& app,
    beauty::endpoint& endpoint,
    const beauty::router& router) :
            _app(app),
            _acceptor(app.ioc()),
            _socket(app.ioc()),
            _retry_timer(app.ioc()),
            _router(router)
{
    boost::system::error_code ec;

    // Open the acceptor
    _acceptor.open(endpoint.protocol(), ec);
    if (ec) {
        fail(ec, "open");
        _app.stop();
        return;
    }

    // Only one server on this port
    _acceptor.set_option(bind_option(true), ec);
    if (ec) {
        fail(ec, "set_option(bind_option)");
        _app.stop();
        return;
    }

    if (endpoint.address().is_v6()) {
        // Unconditionally set IPV6_V6ONLY socket option. This way a consistent behavior
        // is ensured for IPv6 connections. Without setting the option it's not clear
        // whether two separate sockets need to be opened for IPv4 and IPv6 or just
        // a single one suffices. Unfortunately there is no way to get the default value
        // on runtime, thus forcing the option is the only solution.
        _acceptor.set_option(asio::ip::v6_only(true), ec);
        if (ec) {
            fail(ec, "set_option(v6_only)");
            _app.stop();
            return;
        }
    }

    // Bind to the server address
    _acceptor.bind(endpoint, ec);
    if (ec) {
        fail(ec, "bind");
        _app.stop();
        return;
    }

    // Update server endpoint in case of dynamic port allocation
    endpoint.port(_acceptor.local_endpoint().port());

    // Start listening for connections
    _acceptor.listen(asio::socket_base::max_listen_connections, ec);
    if (ec) {
        fail(ec, "listen");
        _app.stop();
        return;
    }
}

//---------------------------------------------------------------------------
acceptor::~acceptor()
{
    stop();
}

//---------------------------------------------------------------------------
void
acceptor::run()
{
    const std::lock_guard lock(_mutex);
    if (!_acceptor.is_open()) {
        return;
    }
    do_accept();
}

//---------------------------------------------------------------------------
void
acceptor::stop()
{
    const std::lock_guard lock(_mutex);
    if (_acceptor.is_open()) {
        _acceptor.close();
    }
    _retry_timer.cancel();
}

//---------------------------------------------------------------------------
void
acceptor::do_accept()
{
    // Each connection carries its own strand, used by its HTTP/S or WebSocket session
    _socket = asio::ip::tcp::socket(asio::make_strand(_app.ioc()));

    _acceptor.async_accept(
        _socket,
        [me = shared_from_this()](auto ec) {
            me->on_accept(ec);
        });
}

//---------------------------------------------------------------------------
void
acceptor::on_accept(boost::system::error_code ec)
{
    if (ec == boost::system::errc::operation_canceled) {
        return; // Nothing to do anymore
    }

    const std::lock_guard lock(_mutex);

    // Accepted just before stop(), the router may be destroyed
    if (!_acceptor.is_open()) {
        return;
    }

    if (ec) {
        fail(ec, "accept");
        // Usually temporary (too many open files), it must not stop the server
        return retry_accept();
    }

    // Too many connections: accepted then closed, not to keep the client waiting
    const auto& max_connections = _router.max_connections();
    if (max_connections && _router.connections().size() >= *max_connections) {
        _socket.close(ec);
    }
    else {
        // Create the session SLL or not and run it
        if (_app.is_ssl_activated()) {
#if BEAUTY_ENABLE_OPENSSL
            std::make_shared<session_https>(std::move(_socket), _router, _app.ssl_context())->run();
#endif
        } else {
            std::make_shared<session_http>(std::move(_socket), _router)->run();
        }
    }

    // Accept another connection
    do_accept();
}

//---------------------------------------------------------------------------
void
acceptor::retry_accept()
{
    _retry_timer.expires_after(accept_retry_delay);
    _retry_timer.async_wait([me = shared_from_this()](auto ec) {
        const std::lock_guard lock(me->_mutex);

        // The acceptor may have been stopped in the meantime
        if (!ec && me->_acceptor.is_open()) {
            me->do_accept();
        }
    });
}

}
