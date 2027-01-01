#include <doctest/doctest.h>

#include <beauty/server.hpp>
#include <beauty/client.hpp>

#include <boost/json.hpp>

#include <string>
#include <utility>

// --------------------------------------------------------------------------
struct SwaggerFixture
{
    SwaggerFixture()
    {
        beauty::server_info info;
        info.title = "SwaggerFixture";
        info.description = "SwaggerFixture description";
        info.version = "1.0";

        server.info(info);

        server.concurrency(2); // 2 threads are needed here because of synchronous get

        server.get("/index.html", [](const beauty::request& req, beauty::response& res) {
            auto filename = req.a("filename").as_string();

            res.set(beauty::content_type::text_plain);
            res.body() = "GET VERB";
            if (!filename.empty()) res.body() += ":" + filename;
        });

        server.get("/topic/:name", [](const beauty::request& req, beauty::response& res) {
            auto name = req.a("name").as_string();
            res.set(beauty::content_type::text_plain);
            res.body() = name;
        });

        server.post("/topic/:name", [](const beauty::request& req, beauty::response& res) {
            auto name = req.a("name").as_string();
            res.set(beauty::content_type::text_plain);
        });

        server.enable_swagger();
        server.listen();
        port = server.port();
    }

    ~SwaggerFixture() {
        server.stop();
    }

    beauty::server server;
    int port = 0;
};

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(SwaggerFixture, "Get Swagger server info")
{
    std::string url = "http://127.0.0.1:" + std::to_string(port) + "/swagger";

    auto[ec, response] = beauty::client().get(url);

    CHECK_EQ(ec, boost::system::errc::success);

    auto json = boost::json::parse(response.body());

    // /openapi
    CHECK_EQ(json.at("openapi").get_string(), "3.0.1");

    // /info
    CHECK_EQ(json.at("info").at("title").get_string(), "SwaggerFixture");
    CHECK_EQ(json.at("info").at("description").get_string(), "SwaggerFixture description");
    CHECK_EQ(json.at("info").at("version").get_string(), "1.0");
}

// --------------------------------------------------------------------------
TEST_CASE_FIXTURE(SwaggerFixture, "Swagger describes all the verbs of a path")
{
    std::string url = "http://127.0.0.1:" + std::to_string(port) + "/swagger";

    auto[ec, response] = beauty::client().get(url);

    CHECK_EQ(ec, boost::system::errc::success);

    const auto json = boost::json::parse(response.body());
    const auto& topic = json.at("paths").at("/topic/{name}").as_object();

    CHECK_EQ(topic.size(), 2);
    CHECK(topic.contains("get"));
    CHECK(topic.contains("post"));
}

// --------------------------------------------------------------------------
// Document of a server with these routes, see https://spec.openapis.org/oas/v3.0.1
// --------------------------------------------------------------------------
static boost::json::value
get_openapi_document(beauty::server& server)
{
    server.enable_swagger();
    server.listen(0, "127.0.0.1");

    beauty::application client_app;
    const auto [ec, response] = beauty::client(client_app).get(
        "http://127.0.0.1:" + std::to_string(server.port()) + "/swagger");
    REQUIRE_FALSE(ec);

    return boost::json::parse(response.body());
}

// --------------------------------------------------------------------------
TEST_CASE("Swagger gives the responses of each route, which are required")
{
    beauty::application app;
    beauty::server server(app);
    server.add_route("/topic").post([](const beauty::request&, beauty::response&) {});

    const auto document = get_openapi_document(server);
    for (const auto& [path, verbs] : document.at("paths").as_object()) {
        for (const auto& [verb, operation] : verbs.as_object()) {
            INFO(std::string(verb), " ", std::string(path));
            REQUIRE(operation.as_object().contains("responses"));

            const auto& responses = operation.at("responses").as_object();
            REQUIRE_FALSE(responses.empty());
            CHECK(responses.begin()->value().at("description").is_string());
        }
    }
}

// --------------------------------------------------------------------------
// The attributes are strings, unless the route says otherwise
// --------------------------------------------------------------------------
TEST_CASE("Swagger gives a valid type to each parameter")
{
    beauty::route_parameter described_id;
    described_id.name = "id";
    described_id.description = "Only described";

    beauty::route_parameter page;
    page.name = "page";
    page.type = "integer";

    beauty::route_parameter filter;
    filter.name = "filter";

    beauty::route_info info;
    info.route_parameters = {described_id, page, filter};

    beauty::application app;
    beauty::server server(app);
    server.add_route("/topic/:name/:id").get(info, [](const beauty::request&, beauty::response&) {});

    const auto document = get_openapi_document(server);
    const auto& parameters = document.at("paths").at("/topic/{name}/{id}").at("get").at("parameters").as_array();

    std::string types;
    for (const auto& parameter : parameters) {
        types += std::string(parameter.at("name").as_string()) + "="
            + std::string(parameter.at("schema").at("type").as_string()) + " ";
    }
    CHECK_EQ(types, "name=string id=string page=integer filter=string ");
}

// --------------------------------------------------------------------------
// OpenAPI only describes HTTP
// --------------------------------------------------------------------------
TEST_CASE("Swagger ignores the WebSocket routes")
{
    beauty::route_info info;
    info.description = "HTTP route";

    beauty::application app;
    beauty::server server(app);
    server.add_route("/topic")
        .get(info, [](const beauty::request&, beauty::response&) {})
        .ws(beauty::ws_handler{});
    server.add_route("/chat").ws(beauty::ws_handler{});

    const auto document = get_openapi_document(server);
    const auto& paths = document.at("paths").as_object();
    CHECK_EQ(paths.at("/topic").at("get").at("description").as_string(), "HTTP route");
    CHECK_FALSE(paths.contains("/chat"));
}
