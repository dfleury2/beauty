#include <beauty/router.hpp>

#include <algorithm>
#include <set>
#include <stdexcept>

namespace beauty {
// --------------------------------------------------------------------------
router::~router()
{
    _connections.abandon_all();
}

// --------------------------------------------------------------------------
void
router::add_route(beast::http::verb v, route&& r)
{
    if (_are_routes_locked) {
        throw std::logic_error("The route '" + r.path() + "' must be added before listen()");
    }

    _routes[v].push_back(std::move(r));

    std::sort(_routes[v].begin(), _routes[v].end(),
            [](const beauty::route& lh, const beauty::route& rh) {
                const auto lh_segment_count = lh.segments().size();
                const auto rh_segment_count = rh.segments().size();

                if (lh_segment_count < rh_segment_count) return true;
                if (lh_segment_count > rh_segment_count) return false;

                int lh_cost = 0, rh_cost = 0;
                int power = 1;
                for (int i = static_cast<int>(lh_segment_count) - 1; i >= 0; --i) {
                    if (lh.segments()[i][0] == ':') lh_cost += power;
                    if (rh.segments()[i][0] == ':') rh_cost += power;
                    power *= 2;
                }

                return lh_cost < rh_cost;
            });
}

// --------------------------------------------------------------------------
router::routes::const_iterator
router::find(beast::http::verb v) const noexcept
{
    const auto found = _routes.find(v);
    if (found == _routes.end() && v == beast::http::verb::head) {
        return _routes.find(beast::http::verb::get);
    }

    return found;
}

// --------------------------------------------------------------------------
std::uint64_t
router::body_limit(beast::http::verb v, std::string_view target) const noexcept
{
    const auto* route = find_route(v, target);

    const auto limit = route ? route->body_limit().value_or(_body_limit) : _body_limit;

    return limit;
}

// --------------------------------------------------------------------------
std::chrono::steady_clock::duration
router::timeout(beast::http::verb v, std::string_view target) const noexcept
{
    const auto* route = find_route(v, target);

    const auto duration = route ? route->timeout().value_or(_timeout) : _timeout;

    return duration;
}

// --------------------------------------------------------------------------
std::string
router::allowed_methods(std::string_view target) const
{
    // Sorted, the routes are not
    std::set<std::string> methods;
    for (const auto& [verb, verb_routes] : _routes) {
        if (find_route(verb, target)) {
            methods.insert(std::string(beast::http::to_string(verb)));
        }
    }

    // Not always in the routes, see find()
    if (find_route(beast::http::verb::head, target)) {
        methods.insert(std::string(beast::http::to_string(beast::http::verb::head)));
    }

    std::string allowed;
    for (const auto& method : methods) {
        if (!allowed.empty()) {
            allowed += ", ";
        }
        allowed += method;
    }

    return allowed;
}

// --------------------------------------------------------------------------
const route*
router::find_route(beast::http::verb v, std::string_view target) const noexcept
{
    const auto found_method = find(v);
    if (found_method == _routes.end()) {
        return nullptr;
    }

    for (const auto& route : found_method->second) {
        if (route.match(target)) {
            return &route;
        }
    }

    return nullptr;
}

}
