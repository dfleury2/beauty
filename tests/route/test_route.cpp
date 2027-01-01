#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/route.hpp>

// --------------------------------------------------------------------------
TEST_CASE("Empty static route")
{
    beauty::route route("/");

    beauty::request req;

    SUBCASE("/") {
        req.target("/");
        CHECK(route.match(req));
    }

    SUBCASE("/not_match") {
        req.target("/not_match");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("/not_match/neither") {
        req.target("/not_match/neither");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("/:no_no") {
        req.target("/:no_no");
        CHECK_FALSE(route.match(req));
    }
}

// --------------------------------------------------------------------------
TEST_CASE("One length static route")
{
    beauty::route route("/there");

    beauty::request req;

    SUBCASE("/there") {
        req.target("/there");
        CHECK(route.match(req));
    }

    SUBCASE("/") {
        req.target("/");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("/not_match/neither") {
        req.target("/not_match/neither");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("/:no_no") {
        req.target("/:no_no");
        CHECK_FALSE(route.match(req));
    }
}

// --------------------------------------------------------------------------
TEST_CASE("Three length static route")
{
    beauty::route route("/there/and/everywhere");

    beauty::request req;

    SUBCASE("/there/and/everywhere") {
        req.target("/there/and/everywhere");
        CHECK(route.match(req));
    }

    SUBCASE("/") {
        req.target("/");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("/there/and/everywhere/else") {
        req.target("/there/and/everywhere/else");
        CHECK_FALSE(route.match(req));
    }
}

// --------------------------------------------------------------------------
TEST_CASE("One length dynamic route")
{
    beauty::route route("/:there_id");

    beauty::request req;

    SUBCASE("/there") {
        std::string id;
        req.target("/there");
        CHECK(route.match(req));
        CHECK_EQ(req.a("there_id"), "there");
    }

    SUBCASE("/not/there") {
        req.target("/not/there");
        CHECK_FALSE(route.match(req));
    }

}

// --------------------------------------------------------------------------
TEST_CASE("Three length dynamic route")
{
    beauty::route route("/is/:there_id/anybody");

    beauty::request req;

    SUBCASE("/is/there/anybody") {
        std::string id;
        req.target("/is/there/anybody");
        CHECK(route.match(req));
        CHECK_EQ(req.a("there_id"), "there");
    }

    SUBCASE("/is/there/anybody/out") {
        req.target("/is/there/anybody/out");
        CHECK_FALSE(route.match(req));
    }
}

// --------------------------------------------------------------------------
// A path parameter holds the whole segment, whatever it contains, and cannot be
// changed by the query string.
// --------------------------------------------------------------------------
TEST_CASE("Path parameters are independent of the query string")
{
    beauty::route route("/users/:id");

    beauty::request req;

    SUBCASE("query attributes are kept") {
        req.target("/users/42?role=admin");
        CHECK(route.match(req));
        CHECK_EQ(req.a("id").as_string(), "42");
        CHECK_EQ(req.a("role").as_string(), "admin");
    }

    SUBCASE("'&' in a segment does not add an attribute") {
        req.target("/users/42&role=admin");
        CHECK(route.match(req));
        CHECK_EQ(req.a("id").as_string(), "42&role=admin");
        CHECK_EQ(req.a("role").as_string(), "");
    }

    SUBCASE("'=' in a segment does not drop the parameter") {
        req.target("/users/a=b");
        CHECK(route.match(req));
        CHECK_EQ(req.a("id").as_string(), "a=b");
    }

    SUBCASE("the query string does not replace the parameter") {
        req.target("/users/42?id=1");
        CHECK(route.match(req));
        CHECK_EQ(req.a("id").as_string(), "42");
    }
}

// --------------------------------------------------------------------------
TEST_CASE("Path limits")
{
    beauty::route route("/users/:id");

    beauty::request req;

    SUBCASE("missing segment") {
        req.target("/users");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("empty last segment") {
        req.target("/users/");
        CHECK(route.match(req));
        CHECK_EQ(req.a("id").as_string(), "");
    }

    SUBCASE("trailing slash") {
        req.target("/users/42/");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("double slash") {
        req.target("//users/42");
        CHECK_FALSE(route.match(req));
    }

    SUBCASE("'/' in the query string") {
        req.target("/users/42?path=/a/b");
        CHECK(route.match(req));
        CHECK_EQ(req.a("id").as_string(), "42");
        CHECK_EQ(req.a("path").as_string(), "/a/b");
    }

    SUBCASE("empty target") {
        req.target("");
        CHECK_FALSE(route.match(req));
    }
}

// --------------------------------------------------------------------------
// '+' is only a space in the query string
// --------------------------------------------------------------------------
TEST_CASE("'+' in the path and in the query string")
{
    beauty::route route("/files/:name");

    beauty::request req;
    req.target("/files/a+b%2Bc?search=d+e%2Bf");

    REQUIRE(route.match(req));
    CHECK_EQ(req.a("name").as_string(), "a+b+c");
    CHECK_EQ(req.a("search").as_string(), "d e+f");
}

// --------------------------------------------------------------------------
// Only the first '?' is a separator, see RFC 3986, 3.4
// --------------------------------------------------------------------------
TEST_CASE("'?' in the query string")
{
    beauty::route route("/login");

    beauty::request req;
    req.target("/login?next=/search?text=a&lang=fr");

    REQUIRE(route.match(req));
    CHECK_EQ(req.a("next").as_string(), "/search?text=a");
    CHECK_EQ(req.a("lang").as_string(), "fr");
}
