// Sanitizer planted-fault fixtures (tools/unit_san.py --fault <name>). Compiled to nothing unless the build is configured with
// -DMC2_SAN_FAULT=<heap_uaf|signed_overflow|data_race>; the default build carries no fault. A sanitizer row is only trusted
// because it fails on these: each fault must be reported by the sanitizer that owns it and by no other.
#include "doctest.h"

#if defined(MC2_SAN_FAULT_heap_uaf) || defined(MC2_SAN_FAULT_signed_overflow) || defined(MC2_SAN_FAULT_data_race)
#include <climits>
#include <cstdlib>
#include <thread>
#endif

#if defined(MC2_SAN_FAULT_heap_uaf)
TEST_CASE("san-fault: heap use after free") {
    volatile int* p = static_cast<volatile int*>(std::malloc(64 * sizeof(int)));
    p[0] = 7;
    std::free(const_cast<int*>(p));
    CHECK(p[0] == 7);   // AddressSanitizer: heap-use-after-free
}
#endif

#if defined(MC2_SAN_FAULT_signed_overflow)
TEST_CASE("san-fault: signed overflow") {
    volatile int v = INT_MAX;   // volatile: the compiler cannot fold the add away under RelWithDebInfo
    volatile int w = v + 1;     // UndefinedBehaviorSanitizer: signed-integer-overflow
    CHECK(w != 0);
}
#endif

#if defined(MC2_SAN_FAULT_data_race)
TEST_CASE("san-fault: data race") {
    static int shared = 0;   // plain int, no atomic and no lock: two threads write it concurrently
    std::thread a([] { for (int i = 0; i < 100000; ++i) shared = shared + 1; });
    std::thread b([] { for (int i = 0; i < 100000; ++i) shared = shared + 1; });
    a.join();
    b.join();
    CHECK(shared > 0);   // ThreadSanitizer: data race
}
#endif
