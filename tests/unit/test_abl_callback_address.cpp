#include "doctest.h"
#include "../../mclib/abl_callback_address.h"

namespace { void registeredCallback() {} }

TEST_CASE("ABL callback address accepts code and rejects garbage")
{
    CHECK_FALSE(ablCallbackIsBogus(registeredCallback));
    CHECK_FALSE(ablCallbackIsBogus(nullptr));
    CHECK(ablCallbackIsBogus(reinterpret_cast<void (*)()>(std::uintptr_t{0x1000})));
    static int data = 0;
    CHECK(ablCallbackIsBogus(reinterpret_cast<void (*)()>(&data)));
}

TEST_CASE("ABL callback address accepts a low image code range and rejects outside it")
{
    constexpr std::uintptr_t base = 0x00006FFFFA13B000ULL;
    const AblCodeRange range{base, base + 0x1000};
    const std::span<const AblCodeRange> ranges(&range, 1);
    CHECK(ablAddressInCodeRanges(0x00006FFFFA13BAF0ULL, ranges));
    CHECK(ablAddressInCodeRanges(base, ranges));
    CHECK_FALSE(ablAddressInCodeRanges(base - 1, ranges));
    CHECK_FALSE(ablAddressInCodeRanges(base + 0x1000, ranges));
    CHECK_FALSE(ablAddressInCodeRanges(0x1000, ranges));
}
