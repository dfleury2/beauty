#include <beauty/exception.hpp>

#include <beauty/version.hpp>
#include <beauty/request.hpp>
#include <beauty/response.hpp>

namespace beauty {
// --------------------------------------------------------------------------
std::shared_ptr<response>
exception::create_response(const request &req) const
{
    // No status code given, or not a standard one
    const bool is_unknown = _error_code == beast::http::status::unknown;
    const auto status = is_unknown ? beast::http::status::internal_server_error : _error_code;

    auto res = std::make_shared<response>(status, req.version());
    res->set(http::field::server, BEAUTY_PROJECT_VERSION);
    res->set(content_type::text_plain);
    res->keep_alive(req.keep_alive());
    if (!_message.empty()) {
        res->body() = _message;
    }
    return res;
}

}
