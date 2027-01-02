<div align="center">
  <img alt="A Rose" src="https://github.com/dfleury2/beauty/raw/master/docs/rose.png" height="180" />
  <br>
  A simple Http server and client above <a href="https://github.com/boostorg/beast">Boost.Beast</a>
</div>
<br>

Beauty is a layer above <a href="https://github.com/boostorg/beast">Boost.Beast</a> which provide facilities to create Http server or client. Beauty allows the creation of synchronous or asynchronous server and client, and adds some signals and timer management based on <a href="https://github.com/boostorg/asio">Boost.Asio</a>

## Features
- Http or Http/s server or client side
- Websocket, with or without TLS (`wss://` or `ws://`), for server and client (still experimental)
- Synchronous or Asynchronous API
- Timeout support
- Postponed response from server support
- Easy routing server with placeholders
- Timers and signals support included
- Startable and stoppable application event loop
- Customizable thread pool size
- Work-in-progress: Swagger description API

## Examples

- a server

A more complete example is available in examples/server.cpp

```cpp
#include <beauty/beauty.hpp>

int main()
{
    // Create a server
    beauty::server server;

    // Add a default '/' route
    server.add_route("/")
        .get([](const auto& req, auto& res) {
            res.body() = "It's work ;) ... it works! :)";
        });

    // Add a '/person/:id' route
    server.add_route("/person/:id")
        .get([](const auto& req, auto& res) {
            auto id = req.a("id").as_string();
            res.body() = "You asked for the person id: " + id;
        });

    // Open the listening port
    server.listen(8085);
        // Listen will automatically start the loop in a separate thread

    // Wait for the server to stop
    server.wait();
}

```

- a synchronous client

```cpp
#include <beauty/beauty.hpp>

#include <iostream>

int main()
{
    // Create a client
    beauty::client client;

    // Request an URL
    auto[ec, response] = client.get("http://127.0.0.1:8085");

    // Check the result
    if (!ec) {
        if (response.is_status_ok()) {
            // Display the body received
            std::cout << response.body() << std::endl;
        } else {
            std::cout << response.status() << std::endl;
        }
    } else {
        // An error occurred
        std::cout << ec << ": " << ec.message() << std::endl;
    }
}
```
- an asynchronous client

```cpp
#include <beauty/beauty.hpp>

#include <iostream>
#include <chrono>

int main()
{
    // Create a client
    beauty::client client;

    // Request an URL
    client.get("http://127.0.0.1:8085",
               [](auto ec, auto&& response) {
                   // Check the result
                   if (!ec) {
                       if (response.is_status_ok()) {
                           // Display the body received
                           std::cout << response.body() << std::endl;
                       } else {
                           std::cout << response.status() << std::endl;
                       }
                   } else {
                       // An error occurred
                       std::cout << ec << ": " << ec.message() << std::endl;
                   }
               });

    // Need to wait a little bit to received the response
    for (int i = 0; i < 10; ++i) {
        std::cout << '.'; std::cout.flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::cout << std::endl;
}

```

- timers

```cpp
#include <beauty/beauty.hpp>

#include <iostream>

int main()
{
    // Launch a repeatable timer each 250ms
    int timer_count = 4;
    beauty::repeat(0.250, [&timer_count]() {
            std::cout << "Tick..." << std::endl;
            if (--timer_count == 0) {
                std::cout << "Dring !" << std::endl;
                beauty::stop();
            }
        });

    // Launch a one shot timer after 600ms
    beauty::after(0.600, [] {
            std::cout << "Snooze !" << std::endl;
    });

    // Wait for the end
    beauty::wait();
}
```

- signals

```cpp
#include <beauty/beauty.hpp>

#include <iostream>

int main()
{
    // Catch the small signals
    beauty::signal({SIGUSR1, SIGUSR2}, [](int s) {
        std::cout << "Shot miss..." << std::endl;
    });

    // Catch the big one
    beauty::signal(SIGINT, [](int s) {
        std::cout << "Head shot !" << std::endl;
        beauty::stop();
    });

    // Wait for the end
    beauty::wait();
}
```

- Websocket server

Here an example of a simple chat server using websocket, use `ws://127.0.0.1:8085/chat/MyRoom` to connect
to a room named MyRoom.

```cpp
#include <beauty/beauty.hpp>

#include <string>
#include <unordered_map>

using Sessions = std::unordered_map<std::string /* UUID */, std::weak_ptr<beauty::websocket_session>>;
using Rooms = std::unordered_map<std::string /* ROOM */,  Sessions>;

Rooms rooms;

int
main(int argc, char* argv[])
{
    beauty::server server;

    server.add_route("/chat/:room")
        .ws(beauty::ws_handler{
            .on_connect = [](const beauty::ws_context& ctx) {
                rooms[ctx.attributes["room"].as_string()][ctx.uuid] = ctx.ws_session;
            },
            .on_receive = [](const beauty::ws_context& ctx, const char* data, std::size_t size, bool is_text) {
                for (auto& [uuid, session] : rooms[ctx.attributes["room"].as_string()]) {
                    if (auto s = session.lock(); s) {
                        s->send(std::string(data, size));
                    }
                }
            },
            .on_disconnect = [](const beauty::ws_context& ctx) {
                for (auto& [name, room] : rooms) {
                    room.erase(ctx.uuid);
                }
            }
        });

    server.listen(8085);

    beauty::wait();
}

```

A web page of any site can open a WebSocket on your server, even on a local one. Use `on_accept` to
check the request (`Origin`, `Authorization`, `Cookie`...) and refuse the connection with an
exception. By default, all the connections are accepted.

```cpp
beauty::ws_handler handler;
handler.on_accept = [](const beauty::request& req) {
    if (req[beast::http::field::origin] != "https://www.example.com") {
        throw beauty::http_error::client::forbidden("Origin refused");
    }
};
server.add_route("/chat/:room").ws(std::move(handler));
```


- Websocket client

Here an example of a simple client that connect to the previous chat server,
use `ws://127.0.0.1:8085/chat/MyRoom` to connect to a room named MyRoom.

```cpp
int
main(int argc, char* argv[])
{
    beauty::client client;

    // Nothing to do when the connection is already open again
    const auto connect_later = [&client] {
        std::cout << "Retrying connection in 1s..." << std::endl;
        beauty::after(1.0, [&client] {
            std::cout << "Trying connection..." << std::endl;
            client.ws_connect();
        });
    };

    client.ws(argv[1], beauty::ws_handler{
        .on_connect = [](const beauty::ws_context& ctx) {
            std::cout << "--- Connected --- to: " << ctx.remote_endpoint << std::endl;
        },
        .on_receive = [](const beauty::ws_context& ctx, const char* data, std::size_t size, bool is_text) {
            std::cout << "--- Received:\n";
            std::cout.write(data, size);
            std::cout << "\n---" << std::endl;

        },
        .on_disconnect = [connect_later](const beauty::ws_context& ctx) {
            std::cout << "--- Disconnected ---" << std::endl;
            connect_later();
        },
        .on_error = [connect_later](boost::system::error_code ec, const char* what) {
            std::cout << "--- Error: " << ec << ", " << ec.message() << ": " << what << std::endl;
            connect_later();
        }
    });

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
```

`client.ws_close()` closes the connection without stopping the application, once the waiting
messages are sent. On the server side, `ctx.ws_session.lock()->close()` closes a session.


Further examples can be found into the binaries directory at the root of the project.

## Support

The library is free, open source and has no ads, But I need some resources to maintain it.

So, if you find it useful, you can [support me on Ko-fi](https://ko-fi.com/simplecpp) ❤️

[![Support me on Ko-fi](https://img.shields.io/badge/Ko--fi-support%20me-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/simplecpp)


## Build

Beauty depends on Boost.Beast, and on OpenSSL for `https://` and `wss://`. You can rely on Conan 2.x
to get the package or only the FindPackage from CMake. OpenSSL is enabled by default with Conan, but
not without it.

### Linux

For Conan, you need to provide a profile, here, using default as profile.

```shell
git clone https://github.com/dfleury2/beauty.git
cd beauty/
conan install . -pr:h default -pr:b default -b missing
cmake --preset conan-release
cmake --build --preset conan-release
```

If you do not want to use Conan, you can try:

```shell
git clone https://github.com/dfleury2/beauty.git
cd beauty/
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Hope your the dependencies are found on your Linux. The unit tests are built by default and need
[doctest](https://github.com/doctest/doctest) (`doctest-dev` on Debian and Ubuntu), add
`-DBUILD_TESTING=OFF` if you do not have it.

Without Conan, OpenSSL (`libssl-dev` on Debian and Ubuntu) must be enabled explicitly:

```shell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBEAUTY_ENABLE_OPENSSL=ON
cmake --build build
```

If you want to disable openssl with Conan:
```shell
conan install . -o "&:openssl=False" -pr:h default -pr:b default -b missing
```

In case you want to build and run unit tests, you can use the following command:

```shell
git clone https://github.com/dfleury2/beauty.git
cd beauty/
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build
cd build/tests/
ctest
```

To build the examples, you can use the following command:

```shell
git clone https://github.com/dfleury2/beauty.git
cd beauty/
cmake -S . -B build -DBEAUTY_BUILD_EXAMPLES=ON
cmake --build build
cd build/examples/
./beauty_application # or any other example
```

### Linux Makefile

For those who want just a simple Makefile without bothering with dependency management,
in the `docs` directory, there is an example of a simple one-shot Makefile to create a
library archive to be used in another project. It must be used from this directory, and does not
enable OpenSSL:

```shell
cd docs && make -j10
```

The library is `docs/libeauty.a`. A program using it needs the `include` and `docs` directories in
its include path, and must also be linked with Boost.JSON (`-leauty -lboost_json -lpthread`).


### Windows

You must have a valid Conan profile for your version of Visual Studio, here `vs2026`. With
`-b missing`, Conan compiles Boost and OpenSSL when it has no pre-built package for this profile.

```shell
git clone https://github.com/dfleury2/beauty.git
cd beauty
conan install . -o "beauty/*:openssl=False" -o "beauty/*:shared=False" -pr vs2026 -b missing
cmake --preset conan-default
cmake --build --preset conan-release --parallel
```

The binaries will be created in the `build\examples\Release` directory.

For a Full dynamic compilation without SSL:

```shell
git clone https://github.com/dfleury2/beauty.git
cd beauty
conan install . -o "beauty/*:openssl=False" -o "*:shared=True" -pr vs2026 -b missing
cmake --preset conan-default
cmake --build --preset conan-release --parallel
```

To be improved...
