#pragma once

#include <beauty/request.hpp>
#include <beauty/response.hpp>
#include <beauty/websocket_context.hpp>

#include <cstddef>
#include <functional>

namespace beauty {
// See server::ws_queue_limit()
constexpr std::size_t default_ws_queue_limit = 1024 * 1024; // 1 MiB

// --------------------------------------------------------------------------
// Websocket callbacks
// --------------------------------------------------------------------------
using ws_on_connect_cb = std::function<void(const ws_context&)>;
using ws_on_receive_cb = std::function<void(const ws_context&, const char*, std::size_t, bool)>;
using ws_on_disconnect_cb = std::function<void(const ws_context& ctx)>;
using ws_on_error_cb = std::function<void(boost::system::error_code, const char* what)>;
using ws_on_accept_cb = std::function<void(const beauty::request&)>;

// --------------------------------------------------------------------------
struct ws_handler {
    ws_on_connect_cb on_connect = [](const ws_context&) { };
    ws_on_receive_cb on_receive = [](const ws_context&, const char*, std::size_t, bool) {};
    ws_on_disconnect_cb on_disconnect = [](const ws_context&) { };
    ws_on_error_cb on_error = [](boost::system::error_code, const char*) {};

    // Server only, before the connection: an exception refuses it. As for an HTTP route, the
    // client receives the status of a beauty::exception, or an internal server error.
    ws_on_accept_cb on_accept = [](const beauty::request&) {};
};

}
