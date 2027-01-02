#pragma once

#include <beauty/request.hpp>
#include <beauty/response.hpp>
#include <beauty/swagger.hpp>
#include <beauty/websocket_context.hpp>
#include <beauty/websocket_handler.hpp>
#include <beauty/export.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>
#include <string>
#include <string_view>
#include <functional>
#include <memory>

namespace beauty
{
// --------------------------------------------------------------------------
// Http callback
// --------------------------------------------------------------------------
using route_cb = std::function<void(const beauty::request& req, beauty::response& res)>;

// --------------------------------------------------------------------------
class BEAUTY_EXPORT route
{
public:
    explicit route(const std::string& path, route_cb&& cb = [](const auto&, auto&){});
    route(const std::string& path, const beauty::route_info& route_info, route_cb&& cb = [](const auto&, auto&){});
    route(const std::string& path, ws_handler&& handler);

    bool match(beauty::request& req, bool is_websocket = false) const noexcept;

    // Compare only the path of the request target, without extracting the attributes
    [[nodiscard]] bool match(std::string_view target, bool is_websocket = false) const noexcept;

    void execute(const beauty::request& req, beauty::response& res) const {
        _cb(req, res);
    }

    // Websocket
    void accept(const beauty::request& req) const {
        _ws_handler.on_accept(req);
    }
    void connect(const ws_context& ctx) const {
        _ws_handler.on_connect(ctx);
    }
    void receive(const ws_context& ctx, const char* data, std::size_t size, bool is_text) const {
        _ws_handler.on_receive(ctx, data, size, is_text);
    }
    void disconnect(const ws_context& ctx) const {
        _ws_handler.on_disconnect(ctx);
    }
    void error(boost::system::error_code ec, const char* what) const {
        _ws_handler.on_error(ec, what);
    }

    [[nodiscard]] bool is_websocket() const noexcept { return _is_websocket; }
    [[nodiscard]] const std::string& path() const noexcept { return _path; }
    [[nodiscard]] const std::vector<std::string>& segments() const noexcept { return _segments; }
    [[nodiscard]] const beauty::route_info& route_info() const noexcept { return _route_info; }

    // Maximum size of the request body in bytes, the router limit is used if empty
    [[nodiscard]] const std::optional<std::uint64_t>& body_limit() const noexcept { return _body_limit; }
    void body_limit(const std::optional<std::uint64_t>& limit) { _body_limit = limit; }

    // Maximum time between two parts of a body, the router timeout is used if empty
    [[nodiscard]] const std::optional<std::chrono::steady_clock::duration>& timeout() const noexcept
    { return _timeout; }
    void timeout(const std::optional<std::chrono::steady_clock::duration>& duration) { _timeout = duration; }

private:
    void extract_route_info();
    void update_route_info(const beauty::route_info& route_info);

private:
    std::string _path;
    std::vector<std::string> _segments;

    route_cb    _cb;
    bool        _is_websocket{false};
    ws_handler  _ws_handler;
    beauty::route_info  _route_info;
    std::optional<std::uint64_t> _body_limit;
    std::optional<std::chrono::steady_clock::duration> _timeout;
};

}
