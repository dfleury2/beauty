#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/attributes.hpp>
#include <beauty/exception.hpp>

// --------------------------------------------------------------------------
TEST_CASE("Empty value")
{
    beauty::attributes attributes;

    CHECK_EQ(attributes["empty"], "");
}

// --------------------------------------------------------------------------
TEST_CASE("Insert value")
{
    beauty::attributes attributes;
    attributes.insert("key", "value");

    CHECK_EQ(attributes["key"], "value");
}

// --------------------------------------------------------------------------
TEST_CASE("Target split constructor")
{
    beauty::attributes attributes("key=value");

    CHECK_EQ(attributes["key"], "value");
}

// --------------------------------------------------------------------------
TEST_CASE("Target multiple split constructor")
{
    beauty::attributes attributes("key1=value1&key2=value2");

    CHECK_EQ(attributes["key1"], "value1");
    CHECK_EQ(attributes["key2"], "value2");
}

// --------------------------------------------------------------------------
// Only the first '=' is a separator: usual in base64 or in signed tokens
// --------------------------------------------------------------------------
TEST_CASE("Value containing a separator")
{
    beauty::attributes attributes("token=YQ==&filter=a=b&empty=&last=1");

    CHECK_EQ(attributes["token"], "YQ==");
    CHECK_EQ(attributes["filter"], "a=b");
    CHECK_EQ(attributes["last"], "1");

    CHECK_NE(attributes.find("empty"), attributes.end());
    CHECK_EQ(attributes["empty"], "");
}

// --------------------------------------------------------------------------
TEST_CASE("As integer/double/string")
{
    beauty::attributes attributes;
    attributes.insert("key1", "1");
    attributes.insert("key2", "123");
    attributes.insert("key3", "0");

    CHECK_EQ(attributes["key1"].as_integer(), 1);
    CHECK_EQ(attributes["key2"].as_integer(), 123);
    CHECK_EQ(attributes["key3"].as_integer(), 0);
    CHECK_EQ(attributes["key4"].as_integer(789), 789);

    attributes.insert("key11", "1.5");
    attributes.insert("key21", "123.8");
    attributes.insert("key31", "0.4");

    CHECK_EQ(attributes["key11"].as_double(), 1.5);
    CHECK_EQ(attributes["key21"].as_double(), 123.8);
    CHECK_EQ(attributes["key31"].as_double(), 0.4);

    CHECK_EQ(attributes["key11"].as_string(), "1.5");
    CHECK_EQ(attributes["key21"].as_string(), "123.8");
    CHECK_EQ(attributes["key31"].as_string(), "0.4");
}

// --------------------------------------------------------------------------
TEST_CASE("As boolean")
{
    beauty::attributes attributes;
    attributes.insert("key1", "1");
    attributes.insert("key2", "true");
    attributes.insert("key3", "yes");

    attributes.insert("key4", "0");
    attributes.insert("key5", "false");
    attributes.insert("key6", "no");

    attributes.insert("key7", "unknown");

    CHECK(attributes["key1"].as_boolean());
    CHECK(attributes["key2"].as_boolean());
    CHECK(attributes["key3"].as_boolean());

    CHECK_FALSE(attributes["key4"].as_boolean());
    CHECK_FALSE(attributes["key5"].as_boolean());
    CHECK_FALSE(attributes["key6"].as_boolean());

    CHECK_FALSE(attributes["key7"].as_boolean());

    CHECK_FALSE(attributes["not_set"].as_boolean());
    CHECK(attributes["still_not_set"].as_boolean(true));
}

// --------------------------------------------------------------------------
TEST_CASE("Escaped names")
{
    beauty::attributes attributes("first%20name=Ada&last+name=Lovelace");

    CHECK_EQ(attributes["first name"], "Ada");
    CHECK_EQ(attributes["last name"], "Lovelace");
}

// --------------------------------------------------------------------------
TEST_CASE("Name without value")
{
    beauty::attributes attributes("debug&&last=1");

    CHECK_NE(attributes.find("debug"), attributes.end());
    CHECK_EQ(attributes["debug"], "");
    CHECK_EQ(attributes["last"], "1");

    // Nothing between two separators
    CHECK_EQ(attributes.find(""), attributes.end());
}

// --------------------------------------------------------------------------
// The value comes from the client: this is its error, not the one of the server
// --------------------------------------------------------------------------
TEST_CASE("Invalid numbers")
{
    using beauty::http_error::client::bad_request;

    for (const auto* value : {"abc", "12abc", "1.5x", "12 ", "-"}) {
        INFO("Value ", value);
        const beauty::attribute attribute(value);

        CHECK_THROWS_AS((void)attribute.as_integer(), bad_request);
        CHECK_THROWS_AS((void)attribute.as_double(), bad_request);
    }

    // Too big, or not an integer
    CHECK_THROWS_AS((void)beauty::attribute("99999999999").as_integer(), bad_request);
    CHECK_THROWS_AS((void)beauty::attribute("1.5").as_integer(), bad_request);
    CHECK_THROWS_AS((void)beauty::attribute("1e999").as_double(), bad_request);

    CHECK_EQ(beauty::attribute("-12").as_integer(), -12);
    CHECK_EQ(beauty::attribute("-1.5e2").as_double(), -150.0);
}
