#include <beauty/url.hpp>

#include <beauty/base64.hpp>
#include <beauty/utils.hpp>

#include <boost/asio/ip/address.hpp>

#include <algorithm>
#include <cctype>
#include <iostream>
#include <charconv>

namespace {
// --------------------------------------------------------------------------
std::pair<std::string_view, std::string_view>
split_pair(const std::string_view& view, char sep, bool mandatory_left = true)
{
    std::pair<std::string_view, std::string_view> tmp;

    auto pair_split = beauty::split(view, sep);
    if (pair_split.size() == 1) {
        (mandatory_left ? tmp.first : tmp.second) = pair_split[0];
    } else if (pair_split.size() == 2) {
        tmp.first   = pair_split[0];
        tmp.second  = pair_split[1];
    } else {
        throw std::runtime_error("Invalid URL format for [" + std::string(view) + "]");
    }

    return tmp;
}

// --------------------------------------------------------------------------
// An IPv6 address is between brackets, to separate it from the port
std::string
add_brackets(const std::string& host)
{
    const bool is_ipv6 = host.find(':') != std::string::npos;

    return is_ipv6 ? "[" + host + "]" : host;
}
}

namespace beauty
{
// --------------------------------------------------------------------------
url::url(std::string u) : _url(std::move(u))
{
    // A space or a line break would change the HTTP request: they must be escaped
    const bool is_valid = std::none_of(_url.begin(), _url.end(), [](unsigned char character) {
        return std::iscntrl(character) || character == ' ';
    });
    if (!is_valid) {
        throw std::runtime_error("Invalid character in URL [" + _url + "]");
    }

    // The fragment is never sent to the server
    _url.resize(std::min(_url.find('#'), _url.size()));

    //    0      1                 2 = host             3 = path
    // <scheme>://[[login][:password]@]<host>[:port][/path][?query]
    auto url_split = beauty::split(_url, '/');

    // The query may directly follow the host
    if (url_split.size() >= 3) {
        url_split[2] = url_split[2].substr(0, url_split[2].find('?'));
    }

    if (url_split.size() < 3 ||
            !url_split[1].empty() ||
            url_split[2].empty()) {
        throw std::runtime_error("Invalid URL format for [" + _url + "]");
    }

    // <scheme>:
    _scheme = url_split[0];
    if (!_scheme.empty() && *_scheme.rbegin() == ':') {
        _scheme.remove_suffix(1);
    }

    // Not case-sensitive: changed in the full url, at its start, which is viewed by the scheme
    std::transform(_scheme.begin(), _scheme.end(), _url.begin(),
        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });

    // [[login][:password]@]<host>[:port]
    auto [user_info, host] = split_pair(url_split[2], '@', false);
    if (!user_info.empty()) {
        // The password may contain other ':'
        const auto separator = user_info.find(':');
        _login = user_info.substr(0, separator);
        if (separator != std::string_view::npos) {
            _password = user_info.substr(separator + 1);
        }
    }
    if (!host.empty()) {
        // IPv6
        if (host[0] == '[') {
            auto found = host.find(']');
            if (found == std::string::npos)
                throw std::runtime_error("Invalid URL format for IPv6 [" + std::string(host) + "]");

            _host = host.substr(1, found - 1);
            if ((found = host.find(':', found + 1)) != std::string::npos) {
                _port_view = host.substr(found + 1);
                if (_port_view.empty()) {
                    throw std::runtime_error("Invalid port for IPv6 [" + std::string(host) + "]");
                }
            }
        }
        else {
            std::tie(_host, _port_view) = split_pair(host, ':');
        }
    }
    if (!_port_view.empty()) {
        const auto* port_end = _port_view.data() + _port_view.size();
        auto[parsed_end, ec] = std::from_chars(_port_view.data(), port_end, _port);
        if (ec != std::errc() || parsed_end != port_end) {
            throw std::runtime_error("Invalid port number " + std::string(_port_view));
        }
    }

    // [/path][?query]
    if (url_split.size() >= 3) {
        // Compute the start of the path
        std::size_t pos = url_split[0].size() + 1
                + url_split[1].size() + 1
                + url_split[2].size();
        // Find the start of the query '?'
        auto found_query = _url.find('?', pos);
        if (found_query != std::string::npos) {
            _path = std::string_view(&_url[pos], found_query - pos);
            _query = std::string_view(&_url[found_query]);
        } else {
            _path = std::string_view(&_url[pos]);
        }
    }
}

// --------------------------------------------------------------------------
url&
url::operator=(const url& other)
{
    _url = other._url;
    _port = other._port;

    // Same part of the url, viewed in this one
    const auto own_view = [this, &other](std::string_view part) {
        if (part.empty()) {
            return std::string_view();
        }

        return std::string_view(_url).substr(part.data() - other._url.data(), part.size());
    };
    _scheme = own_view(other._scheme);
    _login = own_view(other._login);
    _password = own_view(other._password);
    _host = own_view(other._host);
    _port_view = own_view(other._port_view);
    _path = own_view(other._path);
    _query = own_view(other._query);

    return *this;
}

// --------------------------------------------------------------------------
bool
url::is_ip_address() const
{
    boost::system::error_code ec;
    boost::asio::ip::make_address(host(), ec);

    return !ec;
}

// --------------------------------------------------------------------------
std::string
url::host_header() const
{
    std::string header = add_brackets(host());

    // The default port of the scheme is implicit
    constexpr unsigned short http_port = 80;
    constexpr unsigned short https_port = 443;
    const bool is_default_port = (is_http() && _port == http_port) || (is_https() && _port == https_port);

    if (!_port_view.empty() && !is_default_port) {
        header += ":" + std::to_string(_port);
    }

    return header;
}

// --------------------------------------------------------------------------
std::string
url::authorization_header() const
{
    if (_login.empty() && _password.empty()) {
        return {};
    }

    return "Basic " + base64::encode(unescape(escape_plus(login() + ":" + password())));
}

// --------------------------------------------------------------------------
std::string
url::strip_login_password() const {
    return scheme() + "://" + add_brackets(host())
           + (port() ? ":" + std::to_string(port()) : "")
           + path();
}

}
