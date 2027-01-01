#pragma once

#include <boost/asio.hpp>

#include <chrono>
#include <string>

namespace beauty::test {
// --------------------------------------------------------------------------
// Send a request as is, and return all what the server sends until it closes the
// connection or until the timeout
// --------------------------------------------------------------------------
inline std::string
send_raw_request(int port, const std::string& request,
    std::chrono::milliseconds timeout = std::chrono::seconds(2))
{
    namespace asio = boost::asio;

    asio::io_context ioc;
    asio::ip::tcp::socket client(ioc);
    client.connect({asio::ip::make_address("127.0.0.1"), static_cast<asio::ip::port_type>(port)});
    asio::write(client, asio::buffer(request));

    std::string received;
    asio::async_read(client, asio::dynamic_buffer(received),
        [](boost::system::error_code, std::size_t) {});
    ioc.run_for(timeout);

    // The buffer of a pending read is bigger than what has been received
    const auto end = received.find('\0');

    return received.substr(0, end);
}

// --------------------------------------------------------------------------
// The server closes the connection after its response: no need to wait for the timeout
// --------------------------------------------------------------------------
inline std::string
get_raw_response(int port, const std::string& target)
{
    return send_raw_request(port,
        "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
}
}
