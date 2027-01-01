#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <beauty/sha1.hpp>

#include <cstddef>
#include <string>

// --------------------------------------------------------------------------
static std::string
sha1(const std::string& text)
{
    beauty::SHA1 hash;
    hash.update(text);

    return hash.final();
}

// --------------------------------------------------------------------------
// Examples of the RFC 3174 and of the FIPS 180-2
// --------------------------------------------------------------------------
TEST_CASE("Known digests")
{
    constexpr std::size_t million = 1'000'000;

    CHECK_EQ(sha1(""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK_EQ(sha1("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK_EQ(sha1("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
        "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    CHECK_EQ(sha1(std::string(million, 'a')), "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

// --------------------------------------------------------------------------
// The text is read by blocks of 64 bytes, whose last 8 bytes contain its size
// --------------------------------------------------------------------------
TEST_CASE("Sizes around a block")
{
    CHECK_EQ(sha1(std::string(55, 'a')), "c1c8bbdc22796e28c0e15163d20899b65621d65a");
    CHECK_EQ(sha1(std::string(56, 'a')), "c2db330f6083854c99d4b5bfb6e8f29f201be699");
    CHECK_EQ(sha1(std::string(63, 'a')), "03f09f5b158a7a8cdad920bddc29b81c18a551f5");
    CHECK_EQ(sha1(std::string(64, 'a')), "0098ba824b5c16427bd7a1122a5a442a25ec644d");
    CHECK_EQ(sha1(std::string(65, 'a')), "11655326c708d70319be2610e8a57d9a5b959d3b");
}

// --------------------------------------------------------------------------
TEST_CASE("Text given in several parts")
{
    beauty::SHA1 hash;
    hash.update("a");
    hash.update("b");
    hash.update("c");
    CHECK_EQ(hash.final(), sha1("abc"));

    // The object can be used again
    hash.update("abc");
    const auto digest = hash.digest();
    CHECK_EQ(digest.front(), 0xa9);
    CHECK_EQ(digest.back(), 0x9d);
}
