#include "turn_crypto.h"
#include <limits>
#include <stdexcept>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <CommonCrypto/CommonHMAC.h>
#include <stdlib.h>
#else
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif

namespace mc2::net::turncrypto {
namespace {
[[noreturn]] void failed() { throw std::runtime_error("relay crypto failed"); }
#ifdef _WIN32
ULONG count(std::size_t n) {
    if (n > (std::numeric_limits<ULONG>::max)()) failed();
    return static_cast<ULONG>(n);
}
// An empty secret is a plain hash, otherwise an HMAC.
void hash(LPCWSTR algorithm, std::span<const std::uint8_t> secret, std::span<const std::uint8_t> input, std::span<std::uint8_t> output) {
    BCRYPT_ALG_HANDLE provider = nullptr;
    BCRYPT_HASH_HANDLE state = nullptr;
    if (BCryptOpenAlgorithmProvider(&provider, algorithm, nullptr, secret.empty() ? 0 : BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0) failed();
    const bool ok =
        BCryptCreateHash(provider, &state, nullptr, 0, secret.empty() ? nullptr : const_cast<PUCHAR>(secret.data()), count(secret.size()), 0) >= 0 &&
        BCryptHashData(state, const_cast<PUCHAR>(input.data()), count(input.size()), 0) >= 0 &&
        BCryptFinishHash(state, output.data(), count(output.size()), 0) >= 0;
    if (state) BCryptDestroyHash(state);
    BCryptCloseAlgorithmProvider(provider, 0);
    if (!ok) failed();
}
#endif
}

Key md5(std::string_view text) {
    Key out{};
#ifdef _WIN32
    hash(BCRYPT_MD5_ALGORITHM, {}, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, out);
#elif defined(__APPLE__)
    if (text.size() > (std::numeric_limits<CC_LONG>::max)()) failed();
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (!CC_MD5(text.data(), static_cast<CC_LONG>(text.size()), out.data())) failed();
#pragma clang diagnostic pop
#else
    unsigned length = 0;
    if (EVP_Digest(text.data(), text.size(), out.data(), &length, EVP_md5(), nullptr) != 1 || length != out.size()) failed();
#endif
    return out;
}

Mac hmacSha1(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data) {
    Mac out{};
#ifdef _WIN32
    hash(BCRYPT_SHA1_ALGORITHM, key, data, out);
#elif defined(__APPLE__)
    CCHmac(kCCHmacAlgSHA1, key.data(), key.size(), data.data(), data.size(), out.data());
#else
    if (key.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) failed();
    unsigned length = 0;
    if (!HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()), data.data(), data.size(), out.data(), &length) || length != out.size()) failed();
#endif
    return out;
}

void randomBytes(std::span<std::uint8_t> out) {
    if (out.empty()) return;
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, out.data(), count(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) failed();
#elif defined(__APPLE__)
    arc4random_buf(out.data(), out.size());
#else
    if (out.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) failed();
    if (RAND_bytes(out.data(), static_cast<int>(out.size())) != 1) failed();
#endif
}
}
