#pragma once

#include <beauty/route.hpp>
#include <beauty/export.hpp>

#include <boost/beast.hpp>

#include <cstdint>
#include <string_view>

namespace beast = boost::beast;

namespace beauty
{
// --------------------------------------------------------------------------
class BEAUTY_EXPORT router {
public:
    using routes = std::unordered_map<beast::http::verb, std::vector<route>>;

    void add_route(beast::http::verb v, route&& r);

    routes::const_iterator find(beast::http::verb v) const noexcept {
        return _routes.find(v);
    }

    // Maximum size of the request bodies in bytes, for the routes without their own limit
    [[nodiscard]] std::uint64_t body_limit() const noexcept { return _body_limit; }
    void body_limit(std::uint64_t limit) noexcept { _body_limit = limit; }

    // Body limit of the route matching this request target
    [[nodiscard]] std::uint64_t body_limit(beast::http::verb v, std::string_view target) const noexcept;

    routes::const_iterator begin() const noexcept { return _routes.begin(); }
    routes::const_iterator end() const noexcept { return _routes.end(); }

private:
    static constexpr std::uint64_t default_body_limit = 10 * 1024 * 1024; // 10 MiB

    routes      _routes;
    std::uint64_t _body_limit{default_body_limit};
};

}
