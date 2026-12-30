#include <beauty/beauty.hpp>

int main()
{
    beauty::server server;
    server.add_route("/").get([](const beauty::request&, beauty::response& response) {
        response.body() = "Installed";
    });

    return 0;
}
