// ACCESS-13: the caption queue (code/caption_queue.h) shows one line at a time in spoken order, derives a reading
// time when the source gives none, and bounds the waiting list. Offline, header-only.
#include "doctest.h"
#include "../../code/caption_queue.h"

#include <string>

using namespace mc2::captions;

TEST_CASE("captions: display time is the given duration or the reading time, clamped") {
    CHECK(displaySeconds({"", "Hi", 0.f}) == kMinSeconds);
    CHECK(displaySeconds({"", "Hi", 4.f}) == 4.f);
    CHECK(displaySeconds({"", "Hi", 60.f}) == kMaxSeconds);
    CHECK(displaySeconds({"", std::string(1000, 'x'), 0.f}) == kMaxSeconds);
    CHECK(displaySeconds({"Betty", std::string(45, 'x'), 0.f}) == doctest::Approx(50 * kSecondsPerChar));
    CHECK(label({"Betty", "Enemy detected.", 0.f}) == "Betty: Enemy detected.");
    CHECK(label({"", "Enemy detected.", 0.f}) == "Enemy detected.");
}

TEST_CASE("captions: lines show one at a time in spoken order and the queue empties") {
    Queue q;
    CHECK(q.current() == nullptr);
    CHECK_FALSE(q.push({"Betty", "", 2.f}));
    CHECK(q.current() == nullptr);
    CHECK(q.push({"Betty", "one", 2.f}));
    CHECK(q.push({"Pilot", "two", 3.f}));
    REQUIRE(q.current());
    CHECK(q.current()->text == "one");
    CHECK(q.pending() == 1);
    q.update(0.f);
    q.update(-1.f);
    CHECK(q.remaining() == 2.f);
    q.update(1.5f);
    CHECK(q.current()->text == "one");
    q.update(1.f);   // 0.5 s over: carried into the next line
    REQUIRE(q.current());
    CHECK(q.current()->text == "two");
    CHECK(q.current()->speaker == "Pilot");
    CHECK(q.remaining() == doctest::Approx(2.5f));
    CHECK(q.pending() == 0);
    q.update(2.5f);
    CHECK(q.current() == nullptr);
    CHECK(q.remaining() == 0.f);
    CHECK(q.push({"", "three", 0.f}));
    REQUIRE(q.current());
    CHECK(q.current()->seconds == kMinSeconds);
}

TEST_CASE("captions: one long frame can pass several lines; the waiting list is bounded, oldest waiting line dropped") {
    Queue q;
    q.push({"", "a", 2.f});
    q.push({"", "b", 2.f});
    q.push({"", "c", 2.f});
    q.update(4.5f);
    REQUIRE(q.current());
    CHECK(q.current()->text == "c");
    CHECK(q.remaining() == doctest::Approx(1.5f));
    q.clear();
    CHECK(q.current() == nullptr);
    CHECK(q.pending() == 0);

    q.push({"", "shown", 2.f});
    for (std::size_t i = 0; i < kMaxPending + 2; ++i) q.push({"", "p" + std::to_string(i), 2.f});
    CHECK(q.pending() == kMaxPending);
    CHECK(q.dropped() == 2);
    CHECK(q.current()->text == "shown");   // the line on screen is never dropped
    q.update(2.f);
    CHECK(q.current()->text == "p2");
}
