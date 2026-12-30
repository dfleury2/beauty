#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/base64.hpp>

#include <algorithm>
#include <array>
#include <string>

// --------------------------------------------------------------------------
TEST_CASE("Encode Decode")
{
    std::string source = "Hello world";
    std::string encoded = beauty::base64::encode(source);
    CHECK_EQ(encoded, "SGVsbG8gd29ybGQ=");

    std::string decoded = beauty::base64::decode(encoded);

    CHECK_EQ(decoded, source);
}

TEST_CASE("Encode suite")
{
    CHECK_EQ(beauty::base64::encode("") ,"");
    CHECK_EQ(beauty::base64::encode("f") ,"Zg==");
    CHECK_EQ(beauty::base64::encode("fo") ,"Zm8=");
    CHECK_EQ(beauty::base64::encode("foo") ,"Zm9v");
    CHECK_EQ(beauty::base64::encode("foob") ,"Zm9vYg==");
    CHECK_EQ(beauty::base64::encode("fooba") ,"Zm9vYmE=");
    CHECK_EQ(beauty::base64::encode("foobar") ,"Zm9vYmFy");
}

// --------------------------------------------------------------------------
// Bytes above 127 are negative with a signed char: they must not be used as an index
// --------------------------------------------------------------------------
TEST_CASE("Decode bytes above 127")
{
    constexpr int first_byte = 128;
    constexpr int last_byte = 255;

    for (int byte = first_byte; byte <= last_byte; ++byte) {
        CAPTURE(byte);
        const std::string invalid(1, static_cast<char>(byte));

        CHECK_EQ(beauty::base64::decode(invalid + "WJj"), "");
        CHECK_EQ(beauty::base64::decode("YWJ" + invalid), "");
        CHECK_EQ(beauty::base64::decode("YWJj" + invalid + invalid + invalid + invalid), "");
    }
}

// --------------------------------------------------------------------------
TEST_CASE("Next decode input skips the bytes above 127")
{
    // Valid values before the table, to detect a read with a negative index
    constexpr std::size_t table_size = 256;
    std::array<int, 2 * table_size> values{};
    int* table = values.data() + table_size;
    std::fill(table, table + table_size, -1);
    table[static_cast<std::size_t>('A')] = 0;

    const std::string text = "\xE9\xFF" "A";
    const auto found = beauty::base64::next_decode_input(text.begin(), text.end(), table);

    CHECK_EQ(found - text.begin(), 2);
}
