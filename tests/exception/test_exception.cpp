#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/exception.hpp>

// --------------------------------------------------------------------------
TEST_CASE("Empty exception")
{
    beauty::exception ex;
}

// --------------------------------------------------------------------------
TEST_CASE("Server exception status code")
{
    CHECK_EQ(beauty::http_error::server::network_authentication_required{}.code(), 511);

    // Status 599 was removed from Boost.Beast in 1.85
#if BOOST_VERSION < 108500
    CHECK_EQ(beauty::http_error::server::network_connect_timeout_error{}.code(), 599);
#endif
}
