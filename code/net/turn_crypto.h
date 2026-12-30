#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// The two hashes and the random numbers the relay protocol (RFC 8489 long-term credentials) needs; the platform's own library, nothing else.
namespace mc2::net::turncrypto {
using Key = std::array<std::uint8_t, 16>;
using Mac = std::array<std::uint8_t, 20>;
Key md5(std::string_view text);
Mac hmacSha1(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data);
void randomBytes(std::span<std::uint8_t> out);
inline bool equal(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) {
    if (a.size() != b.size()) return false;
    unsigned difference = 0;
    for (std::size_t i = 0; i < a.size(); ++i) difference |= static_cast<unsigned>(a[i] ^ b[i]);
    return difference == 0;
}
}
