#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/url.hpp>

#include <exception>
#include <string>

// --------------------------------------------------------------------------
TEST_CASE("Http or https")
{
    CHECK(beauty::url("http://localhost.com").is_http());
    CHECK_FALSE(beauty::url("http://localhost.com").is_https());

    CHECK_FALSE(beauty::url("https://localhost.com").is_http());
    CHECK(beauty::url("https://localhost.com").is_https());
}

// --------------------------------------------------------------------------
TEST_CASE("Host and user info")
{
    SUBCASE("No port") {
        CHECK_EQ(beauty::url("http://localhost.com").host(), "localhost.com");
        CHECK_EQ(beauty::url("http://dfleury@localhost.com").host(), "localhost.com");
        CHECK_EQ(beauty::url("http://dfleury:nopass@localhost.com").host(), "localhost.com");

        CHECK_EQ(beauty::url("http://localhost.com").login(), "");
        CHECK_EQ(beauty::url("http://dfleury@localhost.com").login(), "dfleury");
        CHECK_EQ(beauty::url("http://dfleury:nopass@localhost.com").login(), "dfleury");

        CHECK_EQ(beauty::url("http://localhost.com").password(), "");
        CHECK_EQ(beauty::url("http://dfleury@localhost.com").password(), "");
        CHECK_EQ(beauty::url("http://dfleury:nopass@localhost.com").password(), "nopass");
    }

    SUBCASE("With port") {
        CHECK_EQ(beauty::url("http://localhost.com").port(), 0);
        CHECK_EQ(beauty::url("http://localhost.com:8085").port(), 8085);
        CHECK_EQ(beauty::url("http://dfleury@localhost.com:8085").port(), 8085);
        CHECK_EQ(beauty::url("http://dfleury:nopass@localhost.com:8085").port(), 8085);
    }

    SUBCASE("Ipv6") {
        CHECK_EQ(beauty::url("http://[::1]").host(), "::1");
        CHECK_EQ(beauty::url("http://[::1]:8085").host(), "::1");
        CHECK_EQ(beauty::url("http://[::1]:8085").port(), 8085);
        CHECK_EQ(beauty::url("http://dfleury@[::1]:8085").host(), "::1");
        CHECK_EQ(beauty::url("http://dfleury@[::1]:8085").port(), 8085);
        CHECK_EQ(beauty::url("http://dfleury:nopass@[::1]:8085").port(), 8085);
        CHECK_EQ(beauty::url("ws://[::1]:8085/chat/MyRoom").port(), 8085);
    }
}

// --------------------------------------------------------------------------
TEST_CASE("Path and Query")
{
    SUBCASE("No query") {
        CHECK_EQ(beauty::url("https://localhost.com").path(), "/");
        CHECK_EQ(beauty::url("https://localhost.com/").path(), "/");
        CHECK_EQ(beauty::url("http://127.0.0.1/path").path(), "/path");
        CHECK_EQ(beauty::url("https://127.0.0.1/long/path").path(), "/long/path");
        CHECK_EQ(beauty::url("http://localhost.com/long/path/").path(), "/long/path/");
    }

    SUBCASE("With query") {
        CHECK_EQ(beauty::url("https://localhost.com/").query(), "");
        CHECK_EQ(beauty::url("http://127.0.0.1/?query=yes").query(), "?query=yes");
        CHECK_EQ(beauty::url("http://localhost.com/path?query=yes").query(), "?query=yes");
        CHECK_EQ(beauty::url("https://127.0.0.1/long/path?query=yes").query(), "?query=yes");
        CHECK_EQ(beauty::url("http://localhost.com/long/path/?query=yes").query(), "?query=yes");
    }
}

// --------------------------------------------------------------------------
TEST_CASE("Tcp url")
{
    SUBCASE("No connection id") {
        auto url = beauty::url{"tcp://127.0.0.1:4000/output/XDR-E/1"};
        CHECK_EQ(url.scheme(), "tcp");
        CHECK_EQ(url.login(), "");
        CHECK_EQ(url.host(), "127.0.0.1");
        CHECK_EQ(url.port(), 4000);
        CHECK_EQ(url.path(), "/output/XDR-E/1");
    }

    SUBCASE("No connection id, no port") {
        auto url = beauty::url{"tcp://127.0.0.1/output/XDR-E/1"};
        CHECK_EQ(url.scheme(), "tcp");
        CHECK_EQ(url.login(), "");
        CHECK_EQ(url.host(), "127.0.0.1");
        CHECK_EQ(url.port(), 0);
        CHECK_EQ(url.path(), "/output/XDR-E/1");

        CHECK_EQ(url.strip_login_password(), "tcp://127.0.0.1/output/XDR-E/1");
    }

    SUBCASE("With loing") {
        auto url = beauty::url{"tcp://731747d5e64147da91fad6e9b8062668@127.0.0.1:4000/output/XDR-E/1"};
        CHECK_EQ(url.scheme(), "tcp");
        CHECK_EQ(url.login(), "731747d5e64147da91fad6e9b8062668");
        CHECK_EQ(url.host(), "127.0.0.1");
        CHECK_EQ(url.port(), 4000);

        CHECK_EQ(url.strip_login_password(), "tcp://127.0.0.1:4000/output/XDR-E/1");
    }

    SUBCASE("With login") {
        auto url = beauty::url{"tcp://login:password@127.0.0.1:4000/output/XDR-E/1"};
        CHECK_EQ(url.scheme(), "tcp");
        CHECK_EQ(url.login(), "login");
        CHECK_EQ(url.password(), "password");
        CHECK_EQ(url.host(), "127.0.0.1");
        CHECK_EQ(url.port(), 4000);

        CHECK_EQ(url.strip_login_password(), "tcp://127.0.0.1:4000/output/XDR-E/1");
    }
}


// --------------------------------------------------------------------------
TEST_CASE("Some invalid formats")
{
    CHECK_THROWS(beauty::url(""));
    CHECK_THROWS(beauty::url("http:/"));
    CHECK_THROWS(beauty::url("http://"));
    CHECK_THROWS(beauty::url("http:/dfleury@host@.com"));
    CHECK_THROWS(beauty::url("http:/ex:pan:dst@host.com"));
    CHECK_THROWS(beauty::url("http:/expan:dst@host.com:8085:85"));
    CHECK_THROWS(beauty::url("http:/expan:dst@host.com:port"));
    CHECK_THROWS(beauty::url("http://[::1]:").port(), 0);
}

// --------------------------------------------------------------------------
TEST_CASE("Invalid ports")
{
    CHECK_THROWS(beauty::url("http://localhost.com:port/"));
    CHECK_THROWS(beauty::url("http://localhost.com:8080x/"));
    CHECK_THROWS(beauty::url("http://localhost.com:80 80/"));
    CHECK_THROWS(beauty::url("http://localhost.com:65536/"));
    CHECK_THROWS(beauty::url("http://[::1]:8080x/"));

    CHECK_EQ(beauty::url("http://localhost.com:65535/").port(), 65535);
}

// --------------------------------------------------------------------------
TEST_CASE("Host header")
{
    SUBCASE("With port") {
        CHECK_EQ(beauty::url("http://localhost.com:8085/path").host_header(), "localhost.com:8085");
        CHECK_EQ(beauty::url("http://login:pwd@localhost.com:8085").host_header(), "localhost.com:8085");
        CHECK_EQ(beauty::url("http://[::1]:8085/").host_header(), "[::1]:8085");
    }

    SUBCASE("Without port") {
        CHECK_EQ(beauty::url("http://localhost.com").host_header(), "localhost.com");
        CHECK_EQ(beauty::url("http://[::1]/").host_header(), "[::1]");
    }

    SUBCASE("Default port of the scheme") {
        CHECK_EQ(beauty::url("http://localhost.com:80").host_header(), "localhost.com");
        CHECK_EQ(beauty::url("https://localhost.com:443").host_header(), "localhost.com");
        CHECK_EQ(beauty::url("http://localhost.com:443").host_header(), "localhost.com:443");
        CHECK_EQ(beauty::url("https://localhost.com:80").host_header(), "localhost.com:80");
    }
}

// --------------------------------------------------------------------------
// The URL parts are views on the full URL: a copy must have its own ones.
// These URLs are short enough to be stored inside the std::string itself, so
// changing the original overwrites the text without releasing any memory.
// --------------------------------------------------------------------------
TEST_CASE("Url copies do not depend on the original")
{
    beauty::url original("ws://a:80/x?y");
    beauty::url other;

    SUBCASE("Copy construction") {
        const beauty::url copy(original);
        original = beauty::url("ws://b:90/z?t");
        other = copy;
    }

    SUBCASE("Copy assignment") {
        other = original;
        original = beauty::url("ws://b:90/z?t");
    }

    SUBCASE("Move construction") {
        beauty::url moved(std::move(original));
        original = beauty::url("ws://b:90/z?t");
        other = moved;
    }

    SUBCASE("Move assignment") {
        other = std::move(original);
        original = beauty::url("ws://b:90/z?t");
    }

    CHECK_EQ(original.host(), "b");
    CHECK_EQ(other.scheme(), "ws");
    CHECK_EQ(other.host(), "a");
    CHECK_EQ(other.port_view(), "80");
    CHECK_EQ(other.path(), "/x");
    CHECK_EQ(other.query(), "?y");
}

// --------------------------------------------------------------------------
TEST_CASE("Url scheme is not case-sensitive")
{
    CHECK(beauty::url("HTTP://Host/Path").is_http());
    CHECK(beauty::url("Https://Host/Path").is_https());
    CHECK(beauty::url("WS://Host/Path").is_ws());
    CHECK(beauty::url("WSS://Host/Path").is_wss());

    // The other parts are not changed
    const beauty::url url("HTTPS://Login:Password@Host:443/Path?Query");
    CHECK_EQ(url.scheme(), "https");
    CHECK_EQ(url.login(), "Login");
    CHECK_EQ(url.host(), "Host");
    CHECK_EQ(url.host_header(), "Host");
    CHECK_EQ(url.path(), "/Path");
    CHECK_EQ(url.query(), "?Query");
}

// --------------------------------------------------------------------------
// Otherwise, a URL coming from a user could add headers to the HTTP request
// --------------------------------------------------------------------------
TEST_CASE("Line breaks are refused")
{
    CHECK_THROWS(beauty::url("http://localhost.com/path\r\nX-Header: 1"));
    CHECK_THROWS(beauty::url("http://localhost.com/path?query=\r\nX-Header: 1"));
    CHECK_THROWS(beauty::url("http://localhost.com\r\nX-Header: 1/path"));
}

// --------------------------------------------------------------------------
// A space ends the target of an HTTP request: it must be refused, or escaped
// --------------------------------------------------------------------------
TEST_CASE("No space in the path")
{
    std::string path;
    try {
        path = beauty::url("http://localhost.com/long path").path();
    }
    catch (const std::exception&) {
        // Refused
    }

    CHECK_EQ(path.find(' '), std::string::npos);
}

// --------------------------------------------------------------------------
// The fragment is only for the client, it is never sent to the server
// --------------------------------------------------------------------------
TEST_CASE("The fragment is not in the path nor in the query")
{
    CHECK_EQ(beauty::url("http://localhost.com/path#part").path(), "/path");
    CHECK_EQ(beauty::url("http://localhost.com/path?query=yes#part").query(), "?query=yes");
}

// --------------------------------------------------------------------------
TEST_CASE("Query without path")
{
    std::string host;
    std::string path;
    std::string query;
    CHECK_NOTHROW([&] {
        const beauty::url url("http://localhost.com:8085?query=yes");
        host = url.host();
        path = url.path();
        query = url.query();
    }());

    CHECK_EQ(host, "localhost.com");
    CHECK_EQ(path, "/");
    CHECK_EQ(query, "?query=yes");

    // The separators of the other parts are allowed in the query
    CHECK_EQ(beauty::url("http://localhost.com?mail=me@host.com:80/path").host(), "localhost.com");
    CHECK_EQ(beauty::url("http://localhost.com?mail=me@host.com:80/path").query(), "?mail=me@host.com:80/path");
    CHECK_THROWS(beauty::url("http://?query=yes"));
}

// --------------------------------------------------------------------------
TEST_CASE("Authorization header")
{
    CHECK_EQ(beauty::url("http://localhost.com").authorization_header(), "");

    // "login:password", "login:" and ":password" in base64
    CHECK_EQ(beauty::url("http://login:password@localhost.com").authorization_header(), "Basic bG9naW46cGFzc3dvcmQ=");
    CHECK_EQ(beauty::url("http://login@localhost.com").authorization_header(), "Basic bG9naW46");
    CHECK_EQ(beauty::url("http://:password@localhost.com").authorization_header(), "Basic OnBhc3N3b3Jk");

    // "login:p@ss+word": '+' is not a space there
    CHECK_EQ(beauty::url("http://login:p%40ss+word@localhost.com").authorization_header(), "Basic bG9naW46cEBzcyt3b3Jk");
}

// --------------------------------------------------------------------------
// Only the first ':' is a separator, see RFC 3986, 3.2.1
// --------------------------------------------------------------------------
TEST_CASE("Password with colons")
{
    std::string login;
    std::string password;
    std::string host;
    std::string authorization;
    CHECK_NOTHROW([&] {
        const beauty::url url("http://login:pass:word:@localhost.com:8085/path");
        login = url.login();
        password = url.password();
        host = url.host_header();
        authorization = url.authorization_header();
    }());

    CHECK_EQ(login, "login");
    CHECK_EQ(password, "pass:word:");
    CHECK_EQ(host, "localhost.com:8085");
    CHECK_EQ(authorization, "Basic bG9naW46cGFzczp3b3JkOg==");
}

// --------------------------------------------------------------------------
TEST_CASE("Login and password removed from an IPv6 url")
{
    CHECK_EQ(beauty::url("http://login:password@[::1]:8085/path").strip_login_password(), "http://[::1]:8085/path");
    CHECK_EQ(beauty::url("http://login@[::1]/path").strip_login_password(), "http://[::1]/path");
}

// --------------------------------------------------------------------------
TEST_CASE("Host which is an IP address")
{
    CHECK(beauty::url("https://127.0.0.1:8085/path").is_ip_address());
    CHECK(beauty::url("https://[::1]:8085/path").is_ip_address());

    CHECK_FALSE(beauty::url("https://localhost.com").is_ip_address());
    CHECK_FALSE(beauty::url("https://127.0.0.1.localhost.com").is_ip_address());
    CHECK_FALSE(beauty::url().is_ip_address());
}
