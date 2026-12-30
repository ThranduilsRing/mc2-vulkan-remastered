#include "doctest.h"
#include "../../GameOS/gameos/ground_last.h"
#include <vector>

using mc2::ground_last::Waiting;

TEST_CASE("ground last: waiting draws are recorded once, in order, and only for their frame") {
    std::vector<int> got;
    Waiting<std::vector<int>*> w;
    CHECK_FALSE(w.attach(7, [](std::vector<int>* v) { v->push_back(2); }));   // nothing held: the sky keeps its place
    w.hold(7, [](std::vector<int>* v) { v->push_back(1); });
    CHECK(w.attach(7, [](std::vector<int>* v) { v->push_back(2); }));
    CHECK_FALSE(w.peek(8));                                                   // a later frame never replays an old ground
    w.peek(7)(&got);                                                          // peeked for a submission that failed: still waiting
    CHECK(w.pending(7));
    got.clear();
    w.peek(7)(&got);
    w.consume();
    CHECK(got == std::vector<int>{1, 2});
    CHECK_FALSE(w.peek(7));
    CHECK_FALSE(w.attach(7, [](std::vector<int>*) {}));
}

TEST_CASE("ground last: the order follows a card that stays behind, not one odd frame") {
    mc2::ground_last::Order o;
    for (int i = 0; i < 23; ++i) CHECK_FALSE(o.next(true, true));
    CHECK(o.next(true, true));
    for (int i = 0; i < 400; ++i) CHECK(o.next(true, false));   // done by the end of the scene, not at its start: the order stays
    for (int i = 0; i < 23; ++i) CHECK(o.next(false, false));
    CHECK_FALSE(o.next(false, false));
    for (int i = 0; i < 400; ++i) CHECK_FALSE(o.next(false, i % 2 == 0));
}
