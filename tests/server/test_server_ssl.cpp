#include <doctest/doctest.h>

#if BEAUTY_ENABLE_OPENSSL

#include <beauty/application.hpp>
#include <beauty/client.hpp>
#include <beauty/server.hpp>

#include <boost/asio.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <future>
#include <iterator>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace asio = boost::asio;

namespace {

std::string
read_certificate_file(const std::string& filename)
{
    std::ifstream file(std::string(BEAUTY_TEST_CERTIFICATES_DIR) + "/" + filename);

    return {std::istreambuf_iterator<char>(file), {}};
}

}

// --------------------------------------------------------------------------
// Handshake, reads and postponed writes of several TLS connections, with more
// than one worker thread. The body is large enough to need many TLS records,
// so many partial writes for each response.
// --------------------------------------------------------------------------
TEST_CASE("HTTPS postponed responses completed from user threads")
{
    constexpr int worker_count = 4;
    constexpr int client_count = 4;
    constexpr int requests_per_client = 5;
    constexpr std::size_t body_size = 1024 * 1024;
    constexpr double request_timeout = 10.0; // seconds
    constexpr auto processing_duration = std::chrono::milliseconds(20);

    beauty::certificates certificates;
    certificates.certificat_chain = read_certificate_file("certificat.pem");
    certificates.private_key = read_certificate_file("private_key.pem");
    REQUIRE_FALSE(certificates.certificat_chain.empty());
    REQUIRE_FALSE(certificates.private_key.empty());

    const std::string expected_body(body_size, 'x');

    asio::thread_pool user_threads(worker_count);
    beauty::application app(std::move(certificates));
    beauty::server server(app);
    server.concurrency(worker_count);

    // The delay lets the session register its on_done() before the completion
    server.add_route("/postponed")
        .get([&](const beauty::request&, beauty::response& res) {
            res.postpone();
            asio::post(user_threads, [&expected_body, &res, processing_duration] {
                std::this_thread::sleep_for(processing_duration);
                res.body() = expected_body;
                res.done();
            });
        });
    server.listen(0, "127.0.0.1");

    const std::string url =
        "https://127.0.0.1:" + std::to_string(server.port()) + "/postponed";

    // Each client sends its requests one by one, on the same connection
    std::atomic<int> valid_responses{0};
    std::vector<std::thread> client_threads;
    for (int client_index = 0; client_index < client_count; ++client_index) {
        client_threads.emplace_back([&] {
            beauty::client client(app);

            for (int request_index = 0; request_index < requests_per_client; ++request_index) {
                std::promise<bool> response_valid;
                client.get_before(request_timeout, url,
                    [&](boost::system::error_code ec, beauty::response&& response) {
                        response_valid.set_value(
                            !ec && response.is_status_ok() && response.body() == expected_body);
                    });

                if (response_valid.get_future().get()) {
                    ++valid_responses;
                }
            }
        });
    }

    for (auto& client_thread : client_threads) {
        client_thread.join();
    }
    user_threads.join();

    CHECK_EQ(valid_responses, client_count * requests_per_client);
}

#endif
