// tests/unit/test_draw_record_threads.cpp
// The static-appearance draw-record census (sim_overlap.h noteDrawRecord / flushDrawRecordCounts) is bumped by the draw side and drained by the
// main thread at the extract, concurrently. Counters are relaxed atomics; this drives two writers and a flusher so a ThreadSanitizer unit run
// (tools/unit_san.py tsan) reports any plain access that crept in. Values are not asserted: the counters are private and only printed.
#include "doctest.h"
#include "../../mclib/sim_overlap.h"
#include <thread>

TEST_CASE("draw_record_threads/concurrent_note_and_flush_are_race_free") {
    using mc2::overlap::DrawRecordClass;
    constexpr int kNotes = 20000;
    auto writer = [](DrawRecordClass c) {
        for (int i = 0; i < kNotes; ++i) mc2::overlap::noteDrawRecord(c, (i & 3) != 0);
    };
    std::thread a(writer, DrawRecordClass::Bldg), b(writer, DrawRecordClass::Tree);
    for (uint32_t f = 0; f < 200; ++f) mc2::overlap::flushDrawRecordCounts(f);
    a.join();
    b.join();
    mc2::overlap::flushDrawRecordCounts(1000);
    CHECK(true);
}
