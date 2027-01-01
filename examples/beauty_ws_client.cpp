#include <beauty/beauty.hpp>

#include <iostream>
#include <string>

//------------------------------------------------------------------------------
int
main(int argc, char* argv[])
{
    try {
        if (argc != 2) {
            throw std::runtime_error(
                      "Usage: " + std::string(argv[0]) + " url\n"
                      "Example:\n"
                      "    " + argv[0] + " ws://127.0.0.1:8085/chat/MyRoom");
        }

        beauty::client client;

        // Nothing to do when the connection is already open again
        const auto connect_later = [&client] {
          std::cout << "Retrying connection in 1s..." << std::endl;
          beauty::after(1.0, [&client] {
            std::cout << "Trying connection..." << std::endl;
            client.ws_connect();
          });
        };

        beauty::ws_handler handler;
        handler.on_connect = [](const beauty::ws_context& ctx) {
          std::cout << "--- Connected --- to: " << ctx.remote_endpoint << std::endl;
        };
        handler.on_receive = [](const beauty::ws_context& ctx, const char* data, std::size_t size, bool is_text) {
          std::cout << "--- Received:\n";
          std::cout.write(data, size);
          std::cout << "\n---" << std::endl;

        };
        handler.on_disconnect = [connect_later](const beauty::ws_context& ctx) {
          std::cout << "--- Disconnected ---" << std::endl;
          connect_later();
        };
        handler.on_error = [connect_later](boost::system::error_code ec, const char* what) {
          std::cout << "--- Error: " << ec << ", " << ec.message() << ": "
                    << what << std::endl;
          connect_later();
        };

        client.ws(argv[1], std::move(handler));

        std::cout << "> ";
        std::cout.flush();
        for(std::string line; getline(std::cin, line);) {
            if (line == "q") break;
            std::cout << "> ";
            std::cout.flush();
            client.ws_send(std::move(line));
        }

        // The callbacks use the client: end them before its destruction
        beauty::stop();
    }
    catch(const std::exception& ex) {
        std::cout << ex.what() << std::endl;
        return EXIT_FAILURE;
    }
}
