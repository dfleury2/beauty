#include <beauty/server.hpp>

#include <boost/json.hpp>

#include <limits>
#include <stdexcept>

namespace beauty
{
// --------------------------------------------------------------------------
server::server() :
        _app(beauty::application::Instance())
{}

// --------------------------------------------------------------------------
server::server(beauty::application& app) :
        _app(app)
{}

// --------------------------------------------------------------------------
server::~server()
{
    stop();
}

// --------------------------------------------------------------------------
server::server_route&
server::server_route::add_route(beast::http::verb verb, const server_route_info& info, route_cb&& cb)
{
    beauty::route route(_path, info.route_info, std::move(cb));
    route.body_limit(info.body_limit);
    route.timeout(info.timeout);
    _server._router.add_route(verb, std::move(route));

    return *this;
}

// --------------------------------------------------------------------------
void
server::listen(int port, const std::string& address)
{
    // The system may only keep the lowest bits of a bigger port
    constexpr int max_port = (std::numeric_limits<asio::ip::port_type>::max)(); // Not the Windows macro
    if (port < 0 || port > max_port) {
        throw std::out_of_range("Invalid port number " + std::to_string(port));
    }

    if (!_app.is_started()) {
        _app.start(_concurrency);
    }

    std::vector<std::string> resolve_addresses;
    if (address.empty()) {
        resolve_addresses = {"::", "0.0.0.0"};
    } else {
        resolve_addresses = {address};
    }

    // Two separate connections for both IPv4 and IPv6 are always created. On some operating
    // systems depending on how the operating system is configured it's possible to open
    // a single IPv6 socket and let it listen for IPv4 connections too. However, there is
    // no way to query whether this behavior is enabled on runtime, so a IPv6-only sockets
    // are forced instead (see acceptor::acceptor())
    std::vector<beauty::endpoint> endpoints;
    boost::asio::ip::tcp::resolver resolver{_app.ioc()};
    for (const auto& resolve_address : resolve_addresses) {
        // Resolving synchronously because errors should be propagated directly to
        // the caller of listen()
        auto resolved = resolver.resolve(resolve_address, std::to_string(port));

#if BOOST_VERSION >= 108600
        for (auto&& resolve : resolved) {
            endpoints.push_back(resolve.endpoint());
        }
#else
        while (resolved != boost::asio::ip::tcp::resolver::iterator()) {
            endpoints.push_back(resolved->endpoint());
            resolved++;
        }
#endif
    }

    if (endpoints.empty()) {
        throw std::runtime_error("No endpoints to '" + address + "' resolved");
    }

    // Create the listening ports, the ones of a previous call are still open
    std::vector<std::shared_ptr<beauty::acceptor>> acceptors;
    for (auto& endpoint : endpoints) {
        acceptors.push_back(std::make_shared<beauty::acceptor>(_app, endpoint, _router));
    }
    _endpoints.insert(_endpoints.end(), endpoints.begin(), endpoints.end());
    _acceptors.insert(_acceptors.end(), acceptors.begin(), acceptors.end());

    // The connections will use the routes from now on
    _router.lock_routes();

    // Launch them once the endpoints are known: the routes may use them
    for (const auto& acceptor : acceptors) {
        acceptor->run();
    }
}

// --------------------------------------------------------------------------
void
server::stop()
{
    for (const auto& acceptor : _acceptors) {
        acceptor->stop();
    }
    _acceptors.clear();
    _endpoints.clear();
    _app.stop();
}

// --------------------------------------------------------------------------
void
server::run()
{
    _app.run();
}

// --------------------------------------------------------------------------
void
server::wait()
{
    _app.wait();
}

// --------------------------------------------------------------------------
server&
server::get(const std::string& path, route_cb&& cb)
{
    return get(path, {}, std::move(cb));
}

// --------------------------------------------------------------------------
server&
server::get(const std::string& path, const route_info& route_info, route_cb&& cb)
{
    _router.add_route(
            beast::http::verb::get,
            beauty::route(path, route_info, std::move(cb)));
    return *this;
}

// --------------------------------------------------------------------------
server&
server::ws(const std::string& path, ws_handler&& handler)
{
    _router.add_route(
            beast::http::verb::get,
            beauty::route(path, std::move(handler)));
    return *this;
}

// --------------------------------------------------------------------------
server&
server::put(const std::string& path, route_cb&& cb)
{
    return put(path, {}, std::move(cb));
}

// --------------------------------------------------------------------------
server&
server::put(const std::string& path, const route_info& route_info, route_cb&& cb)
{
    _router.add_route(
            beast::http::verb::put,
            beauty::route(path, route_info, std::move(cb)));
    return *this;
}

// --------------------------------------------------------------------------
server&
server::patch(const std::string& path, route_cb&& cb)
{
    return patch(path, {}, std::move(cb));
}

// --------------------------------------------------------------------------
server&
server::patch(const std::string& path, const route_info& route_info, route_cb&& cb)
{
    _router.add_route(
            beast::http::verb::patch,
            beauty::route(path, route_info, std::move(cb)));
    return *this;
}

// --------------------------------------------------------------------------
server&
server::post(const std::string& path, route_cb&& cb)
{
    return post(path, {}, std::move(cb));
}

// --------------------------------------------------------------------------
server&
server::post(const std::string& path, const beauty::route_info& route_info, route_cb&& cb)
{
    _router.add_route(
            beast::http::verb::post,
            beauty::route(path, route_info, std::move(cb)));
    return *this;
}

// --------------------------------------------------------------------------
server&
server::options(const std::string& path, route_cb&& cb)
{
    return options(path, {}, std::move(cb));
}

// --------------------------------------------------------------------------
server&
server::options(const std::string& path, const beauty::route_info& route_info, route_cb&& cb)
{
    _router.add_route(
            beast::http::verb::options,
            beauty::route(path, route_info, std::move(cb)));
    return *this;
}

// --------------------------------------------------------------------------
server&
server::del(const std::string& path, route_cb&& cb)
{
    return del(path, {}, std::move(cb));
}

// --------------------------------------------------------------------------
server&
server::del(const std::string& path, const beauty::route_info& route_info, route_cb&& cb)
{
    _router.add_route(
            beast::http::verb::delete_,
            beauty::route(path, route_info, std::move(cb)));
    return *this;
}

// --------------------------------------------------------------------------
void
server::enable_swagger(const char* swagger_entrypoint)
{
    route_info ri;
    ri.description = "Swagger API description entrypoint";

    get(swagger_entrypoint, ri,
        [this](const beauty::request& req, beauty::response& response) {
        boost::json::object json_swagger = {
            {"openapi", "3.0.1"},
            {"info", {
                    {"title",       _server_info.title},
                    {"description", _server_info.description},
                    {"version",     _server_info.version}
                }
            }
        };

        auto to_lower = [](std::string s) { for(auto& c : s) c = static_cast<char>(std::tolower(c)); return s; };

        boost::json::object paths;
        for (const auto&[verb, routes] : _router) {
            for (auto&& route : routes) {
                // OpenAPI only describes HTTP
                if (route.is_websocket()) {
                    continue;
                }

                boost::json::object description = {
                        {"description", route.route_info().description}
                };

                // At least one response is required, but the route does not give them
                boost::json::object default_response;
                default_response["description"] = "Undefined";
                boost::json::object responses;
                responses["default"] = std::move(default_response);
                description["responses"] = std::move(responses);

                if (!route.route_info().route_parameters.empty()) {
                    description["parameters"] = boost::json::array();
                    boost::json::array parameters;
                    for (const auto& param : route.route_info().route_parameters) {
                        const std::string type = param.type.empty() ? "string" : param.type;
                        parameters.push_back(boost::json::object{
                            {"name",        param.name},
                            {"in",          param.in},
                            {"description", param.description},
                            {"required",    param.required},
                            {"schema", {
                                {"type", type},
                                {"format", param.format}
                            }}
                        });
                    }
                    description["parameters"] = std::move(parameters);
                }

                if (!route.route_info().tags.empty()) {
                    boost::json::array tags;
                    for (const auto& tag: route.route_info().tags) {
                        tags.push_back(boost::json::string(tag));
                    }

                    description["tags"] = tags; 
                }

                if (!route.route_info().body.body_schemas.empty()) {
                    boost::json::object schemas;
                    for (const auto& schema : route.route_info().body.body_schemas) {
                        schemas[schema.schema_name] = boost::json::object{
                            { "schema", schema.schema }
                        };
                    }
                    description["requestBody"] = boost::json::object{
                        {"required", route.route_info().body.required },
                        {"content", std::move(schemas) }
                    };
                }                

                // A path is described once, with all its verbs
                auto& path = paths[swagger_path(route)];
                if (!path.is_object()) {
                    path.emplace_object();
                }
                path.as_object()[to_lower(std::string(to_string(verb)))] = std::move(description);
            }
        }

        json_swagger["paths"] = std::move(paths);

        std::string body = boost::json::serialize(json_swagger);
        //std::cout << body << std::endl;

        response.set(beauty::http::field::access_control_allow_origin, "*");
        response.set(beauty::content_type::application_json);
        response.body() = std::move(body);
    });
}

}
