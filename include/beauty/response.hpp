#pragma once

#include <beauty/header.hpp>

#include <boost/beast/http.hpp>

#include <functional>
#include <utility>

namespace beast = boost::beast;

namespace beauty
{
namespace http = beast::http;

template<bool SSL>
class session;

// --------------------------------------------------------------------------
class response : public beast::http::response<beast::http::string_body>
{
public:
    using beast::http::response<beast::http::string_body>::response;
    using beast::http::response<beast::http::string_body>::set;
    using beast::http::response<beast::http::string_body>::operator=;

    void set(const beauty::header::content_type& ct) {
        set(beast::http::field::content_type, ct.value);
    }

    void set_header(beast::http::field name, const std::string& value) {
        set(name, value);
    }

    bool is_postponed() const { return _is_postponed; }

    // The response and its connection are kept until done(), which must always be called
    void postpone() { _is_postponed = true; }

    // Send a postponed response, from any thread but only once: the response may be destroyed
    // during the call, and must not be used anymore
    void done()
    {
        // The callbacks are taken first, for the same reason
        const auto user_callback = std::exchange(_cb, []{});
        const auto session_callback = std::exchange(_session_cb, []{});

        user_callback();
        session_callback();
    }

    // Called by done(), before sending the response
    void on_done(std::function<void()>&& cb) {
        _cb = std::move(cb);
    }

    // Result alias and a common helper for no error
    http::status status() const { return result(); }
    bool is_status_ok() const { return status() == http::status::ok; }

private:
    template<bool SSL>
    friend class session;

    bool    _is_postponed = false;
    std::function<void()> _cb = [](){};
    std::function<void()> _session_cb = [](){}; // Sends the response
};
}
