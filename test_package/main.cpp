#include <beauty/beauty.hpp>

#include <cstdlib>
#include <iostream>
#include <string>

int main()
{
    const std::string expected_body = "Packaged";

    // A server on a free port
    beauty::server server;
    server.add_route("/").get([&expected_body](const beauty::request&, beauty::response& response) {
        response.body() = expected_body;
    });
    server.listen(0, "127.0.0.1");

    // A request to this server
    beauty::client client;
    const auto url = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    const auto [error, response] = client.get(url);

    if (error) {
        std::cerr << "Request failed: " << error.message() << std::endl;
        return EXIT_FAILURE;
    }

    if (response.body() != expected_body) {
        std::cerr << "Unexpected body: " << response.body() << std::endl;
        return EXIT_FAILURE;
    }

    std::cout << "Beauty package: OK" << std::endl;

    return EXIT_SUCCESS;
}
