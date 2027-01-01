#pragma once

#include <beauty/certificate.hpp>
#include <beauty/request.hpp>
#include <beauty/response.hpp>
#include <beauty/version.hpp>
#include <beauty/timer.hpp>
#include <beauty/utils.hpp>
#include <beauty/url.hpp>
#include <beauty/websocket_handler.hpp>
#include <beauty/websocket_client.hpp>
#include <beauty/export.hpp>

#include <boost/asio.hpp>
#include <boost/beast.hpp>

#include <cstdint>
#include <iostream>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace asio = boost::asio;
namespace beast = boost::beast;

namespace beauty
{
// Ugly forward declaration to be removed...
template<bool SSL>
class session_client;

using session_client_http = session_client<false>;
#if BEAUTY_ENABLE_OPENSSL
using session_client_https = session_client<true>;
#endif

// --------------------------------------------------------------------------
class BEAUTY_EXPORT client
{
public:
    using client_cb = std::function<void(boost::system::error_code, beauty::response&&)>;
    using client_response = std::pair<boost::system::error_code, beauty::response>;

public:
    client();
    client(beauty::application& app);
#if BEAUTY_ENABLE_OPENSSL
    explicit client(certificates&& c);
#endif

    // Maximum size of the response bodies in bytes, for the next requests. Above it, they end
    // with the error beast::http::error::body_limit.
    client& body_limit(std::uint64_t limit) { _body_limit = limit; return *this; }

    // ---
    // GET
    // ---
    client_response get_before(const beauty::duration& d, const std::string& url);
    void get_before(const beauty::duration& d, const std::string& url, client_cb&& cb);

    client_response get(const std::string& url)
    {
        return get_before(std::chrono::milliseconds(0), url);
    }

    client_response get_before(double seconds, const std::string& url)
    {
        return get_before(std::chrono::milliseconds((int)(seconds * 1000)), url);
    }

    void get(const std::string& url, client_cb&& cb)
    {
        get_before(std::chrono::milliseconds(0), url, std::move(cb));
    }

    void get_before(double seconds, const std::string& url, client_cb&& cb)
    {
        get_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(cb));
    }

    // ------
    // DELETE
    // ------
    client_response
    del_before(const beauty::duration& d, const std::string& url, std::string&& body);
    void del_before(const beauty::duration& d, const std::string& url, std::string&& body, client_cb&& cb);

    client_response
    del(const std::string& url, std::string&& body = "")
    {
        return del_before(std::chrono::milliseconds(0), url, std::move(body));
    }

    client_response
    del_before(double seconds, const std::string& url, std::string&& body = "")
    {
        return del_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body));
    }

    void del(const std::string& url, std::string&& body, client_cb&& cb)
    {
        del_before(std::chrono::milliseconds(0), url, std::move(body), std::move(cb));
    }

    void del(const std::string& url, client_cb&& cb)
    {
        del_before(std::chrono::milliseconds(0), url, "", std::move(cb));
    }

    void del_before(double seconds, const std::string& url, std::string&& body, client_cb&& cb)
    {
        del_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body), std::move(cb));
    }

    void del_before(double seconds, const std::string& url, client_cb&& cb)
    {
        del_before(std::chrono::milliseconds((int)(seconds * 1000)), url, "", std::move(cb));
    }

    // ----
    // POST
    // ----
    client_response
    post_before(const beauty::duration& d, const std::string& url, std::string&& body);
    void post_before(const beauty::duration& d, const std::string& url, std::string&& body, client_cb&& cb);

    client_response
    post(const std::string& url, std::string&& body = "")
    {
        return post_before(std::chrono::milliseconds(0), url, std::move(body));
    }

    void post(const std::string& url, std::string&& body, client_cb&& cb)
    {
        post_before(std::chrono::milliseconds(0), url, std::move(body), std::move(cb));
    }

    void post(const std::string& url, client_cb&& cb)
    {
        post_before(std::chrono::milliseconds(0), url, "", std::move(cb));
    }

    client_response
    post_before(double seconds, const std::string& url, std::string&& body = "")
    {
        return post_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body));
    }

    void post_before(double seconds, const std::string& url, std::string&& body, client_cb&& cb)
    {
        post_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body), std::move(cb));
    }

    void post_before(double seconds, const std::string& url, client_cb&& cb)
    {
        post_before(std::chrono::milliseconds((int)(seconds * 1000)), url, "", std::move(cb));
    }

    // -----
    // PATCH
    // -----
    client_response
    patch_before(const beauty::duration& d, const std::string& url, std::string&& body);
    void patch_before(const beauty::duration& d, const std::string& url, std::string&& body, client_cb&& cb);

    client_response
    patch(const std::string& url, std::string&& body = "")
    {
        return patch_before(std::chrono::milliseconds(0), url, std::move(body));
    }

    void patch(const std::string& url, std::string&& body, client_cb&& cb)
    {
        patch_before(std::chrono::milliseconds(0), url, std::move(body), std::move(cb));
    }

    void patch(const std::string& url, client_cb&& cb)
    {
        patch_before(std::chrono::milliseconds(0), url, "", std::move(cb));
    }

    client_response
    patch_before(double seconds, const std::string& url, std::string&& body = "")
    {
        return patch_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body));
    }

    void patch_before(double seconds, const std::string& url, std::string&& body, client_cb&& cb)
    {
        patch_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body), std::move(cb));
    }

    void patch_before(double seconds, const std::string& url, client_cb&& cb)
    {
        patch_before(std::chrono::milliseconds((int)(seconds * 1000)), url, "", std::move(cb));
    }

    // ---
    // PUT
    // ---
    client_response
    put_before(const beauty::duration& d, const std::string& url, std::string&& body);
    void put_before(const beauty::duration& d, const std::string& url, std::string&& body, client_cb&& cb);

    client_response
    put(const std::string& url, std::string&& body)
    {
        return put_before(std::chrono::milliseconds(0), url, std::move(body));
    }

    void put(const std::string& url, std::string&& body, client_cb&& cb)
    {
        put_before(std::chrono::milliseconds(0), url, std::move(body), std::move(cb));
    }

    client_response
    put_before(double seconds, const std::string& url, std::string&& body)
    {
        return put_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body));
    }

    void put_before(double seconds, const std::string& url, std::string&& body, client_cb&& cb)
    {
        put_before(std::chrono::milliseconds((int)(seconds * 1000)), url, std::move(body), std::move(cb));
    }

    // Low level send request
    client_response
    send_request(beauty::request&& req, const beauty::duration& d, const std::string& url);

    void
    send_request(beauty::request&& req, const beauty::duration& d, const std::string& url, client_cb&& cb);

    // --------------------------------------------------------------------------
    // WebSocket client management
    // --------------------------------------------------------------------------
    void ws(const std::string& url, ws_handler&& handler);
    void ws_connect(); // Connect again, nothing to do when the connection is still open
    void ws_send(std::string&& data);

    // Send the waiting messages, then close the connection. on_disconnect is called at the end,
    // without on_error. ws_connect() can be used at once to open another connection.
    void ws_close();

private:
    static constexpr std::uint64_t default_body_limit = 25 * 1024 * 1024; // 25 MiB

    beauty::application& _app;
    std::uint64_t   _body_limit{default_body_limit};
    url             _url;

    // Waiting for some improvements...no more double shared_ptr
    // One connection by server, the key is "host:port"
    std::map<std::string, std::shared_ptr<session_client_http>> _sessions_http;
#if BEAUTY_ENABLE_OPENSSL
    std::map<std::string, std::shared_ptr<session_client_https>> _sessions_https;
#endif

    // Websocket management
    // Only one is used, according to the URL
    std::shared_ptr<websocket_client> _websocket_client;
#if BEAUTY_ENABLE_OPENSSL
    std::shared_ptr<websocket_client_ssl> _websocket_client_ssl;
#endif
};

}
