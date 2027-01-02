#include "doctest.h"
#include "../../code/order_feedback.h"
#include "../../code/feedback_rules.h"
#include "../../mclib/feedback_log.h"
#include "../../Gates/render_options.h"

// The single bar folds pilot wounds into the mech length (BattleMech::getTotalEffectiveness); the pips are the pilot alone:
// six, one per health point, green at 5-6, yellow at 3-4, red at 1-2.
TEST_CASE("order feedback/pilot pips: lit count and colour for 6, 5, 4, 3, 2, 1, 0 health") {
    using namespace mc2::feedback;
    struct Case { int health; int lit; std::uint32_t colour; };
    const Case cases[] = {
        {6, 6, kPipGreen}, {5, 5, kPipGreen}, {4, 4, kPipYellow}, {3, 3, kPipYellow},
        {2, 2, kPipRed}, {1, 1, kPipRed}, {0, 0, 0},
    };
    for (const auto& c : cases) {
        const float wounds = kPilotLethalWounds - static_cast<float>(c.health);
        CHECK(pilotPipsLit(wounds) == c.lit);
        CHECK(pilotPipColour(pilotPipsLit(wounds)) == c.colour);
    }
    CHECK(pilotPipsLit(kPilotLethalWounds) == 0);           // never negative
    CHECK(pilotPipsLit(kPilotLethalWounds + 3.0f) == 0);
    CHECK(pilotPipsLit(-2.0f) == kPilotPips);               // clamped: never more than six
    CHECK(pilotPipsLit(2.4f) == 4);                         // a half-lost point counts as lost
    CHECK(pilotPipsLit(2.5f) == 3);
    CHECK(pilotPipColour(-1) == 0);
    CHECK(pilotPipColour(9) == kPipGreen);
    CHECK((kPipGreen >> 8 & 0xff) > (kPipGreen >> 16 & 0xff) + 100);   // green, not lilac
}

// The walk arrow is the stock size at every Cursor size. The bar markers (run, jump) are stock size x the player's CursorSize
// scale, the scale the mouse cursor gets.
TEST_CASE("order feedback/bar markers are stock size times the cursor scale and stock at scale 1; the walk arrow never scales") {
    using mc2::feedback::waypointMarkerScale;
    for (const int cursorSize : {-1, 0, 1, 2, 3, 9})
        CHECK(waypointMarkerScale(false, cursorSize) == 1.0f);
    CHECK(waypointMarkerScale(true, 0) == 1.0f);
    CHECK(waypointMarkerScale(true, 3) == 3.0f);
    for (const int cursorSize : {0, 1, 2, 3})
        for (const float stock : {12.0f, 30.0f, 47.5f})
            CHECK(stock * waypointMarkerScale(true, cursorSize) == doctest::Approx(stock * mc2::cursorScaleFactor(cursorSize)));
    for (const float stock : {12.0f, 30.0f, 47.5f}) {
        CHECK(stock * waypointMarkerScale(true, 1) == doctest::Approx(stock * 1.5f));
        CHECK(stock * waypointMarkerScale(true, 2) == doctest::Approx(stock * 2.0f));
        CHECK(stock * waypointMarkerScale(true, 3) == doctest::Approx(stock * 3.0f));
    }
    CHECK(30.0f * waypointMarkerScale(true, 0) == 30.0f);   // scale 1 is the stock size exactly
    // The shipped default is stock, and a saved value out of range reads as 1x like the cursor does.
    const int shippedDefault = mc2::options::RenderOptions{}.cursorSize;
    CHECK(shippedDefault == 0);
    CHECK(waypointMarkerScale(true, shippedDefault) == 1.0f);
    CHECK(waypointMarkerScale(true, 9) == 1.0f);
    CHECK(waypointMarkerScale(true, -1) == 1.0f);
}

TEST_CASE("order feedback/move arrow is 25 to 35 px at 1080p and twice at 4K; shared goals dedupe") {
    using namespace mc2::feedback;
    const float h1080 = moveArrowHeight(600.0f) * 1080.0f / 600.0f;
    CHECK(h1080 >= 25.0f);
    CHECK(moveArrowHeight(600.0f) * 2160.0f / 600.0f == doctest::Approx(2.0f * h1080));
    CHECK(h1080 <= 35.0f);   // 60 px was massive
    CHECK(markStrokeHalfWidth(moveGoalMarkSize(600.0f)) >= 0.75f);   // small marks keep a solid stroke
    CHECK(markStrokeHalfWidth(21.0f) == doctest::Approx(3.0f));
    CHECK(moveGoalMarkSize(600.0f) > 0.0f);
    CHECK(sameMoveGoal(10.0f, 20.0f, 10.2f, 20.1f));
    CHECK_FALSE(sameMoveGoal(10.0f, 20.0f, 12.0f, 20.0f));
}

TEST_CASE("order feedback/the move marker option: none, click only, five seconds, until arrival") {
    using mc2::feedback::moveGoalMarksShown;
    const float arrowUntil = 12.0f;   // ordered at 10 s
    for (int option : {0, 1}) CHECK_FALSE(moveGoalMarksShown(option, 11.0f, arrowUntil));
    CHECK(moveGoalMarksShown(2, 14.9f, arrowUntil));
    CHECK_FALSE(moveGoalMarksShown(2, 15.0f, arrowUntil));
    CHECK(moveGoalMarksShown(3, 500.0f, arrowUntil));
}

TEST_CASE("order feedback/goal marks that overlap on screen join, with their digits or none, and come apart near") {
    using namespace mc2::feedback;
    const float r = 7.0f;
    const auto slot = [](int n) { return 1u << (n - 1); };
    // far: four units, four goals a few world units apart, all within a few pixels
    const std::vector<ScreenMark> far{{500, 400, slot(1), false, 1}, {503, 401, slot(2), true, 1}, {498, 402, slot(3), false, 1}, {501, 399, slot(4), false, 1}};
    const auto one = joinOverlappingMarks(far, r);
    REQUIRE(one.size() == 1);
    CHECK(one[0].count == 4);
    CHECK(one[0].run);
    CHECK(one[0].units == 0u);   // "1 2 3 4" is 7 characters: no digits
    // two units fit: the digits are both, in order
    const auto two = joinOverlappingMarks({far[0], far[1]}, r);
    REQUIRE(two.size() == 1);
    CHECK(two[0].units == (slot(1) | slot(2)));
    CHECK(markDigitLength(slot(10) | slot(11)) == 5);
    CHECK(markDigitLength(slot(1) | slot(2) | slot(3)) == 5);
    // near: the same goals a hand apart on screen stay separate and keep their own digits
    const std::vector<ScreenMark> near{{300, 400, slot(1), false, 1}, {420, 400, slot(2), false, 1}, {540, 400, slot(3), false, 1}, {660, 400, slot(4), false, 1}};
    const auto apart = joinOverlappingMarks(near, r);
    REQUIRE(apart.size() == 4);
    CHECK(apart[3].units == slot(4));
    CHECK(joinOverlappingMarks({}, r).empty());
}

TEST_CASE("order feedback/a goal mark is shown only for a ground point the eye can see") {
    using namespace mc2::feedback;
    const auto flat = [](float, float) { return 0.0f; };
    const auto ridge = [](float x, float) { return x > 400.0f && x < 500.0f ? 80.0f : 0.0f; };   // a hill between eye and goal
    CHECK(groundPointSeen(0, 0, 20, 1000, 0, 0, 5000, 2, flat));
    CHECK_FALSE(groundPointSeen(0, 0, 20, 1000, 0, 0, 5000, 2, ridge));
    CHECK(groundPointSeen(0, 0, 200, 1000, 0, 0, 5000, 2, ridge));   // from high enough the same ridge is below the line
    CHECK_FALSE(groundPointSeen(0, 0, 20, 1000, 0, 0, 500, 2, flat));   // beyond the view
}

TEST_CASE("order feedback/feedback line: spaces and line breaks become underscores, text cut at 60, id -1") {
    CHECK(mc2::feedback::feedbackLine("box", -1, "Mission saved.\nDone now") == "[FEEDBACK v1] kind=box id=-1 text=Mission_saved._Done_now");
    CHECK(mc2::feedback::feedbackLine("betty", 4, "") == "[FEEDBACK v1] kind=betty id=4 text=");
    const std::string longText(100, 'a');
    CHECK(mc2::feedback::feedbackLine("chat", 0, longText) == "[FEEDBACK v1] kind=chat id=0 text=" + std::string(60, 'a'));
}

TEST_CASE("order feedback/rules: radio limits, repair and bay offers, Betty lines") {
    using namespace mc2::feedback;
    enum : long { kNone, kOut, kContact, kAttack, kAck, kBlocked, kIllegal, kOther };
    const RadioIds ids{kOut, kContact, kAttack, kAck, kBlocked, kIllegal};
    struct Radio { const char* name; long msg, last; double lastTime, now, contact, underFire; bool out; RadioCall want; };
    const Radio radio[] = {
        {"weapons out once", kOut, kNone, 0, 100, 0, 0, true, RadioCall::Limited},
        {"weapons out first time", kOut, kNone, 0, 100, 0, 0, false, RadioCall::Speak},
        {"contact 14.9 s ago", kContact, kNone, 0, 100, 85.1, 0, false, RadioCall::Limited},
        {"contact exactly 15 s ago", kContact, kNone, 0, 100, 85, 0, false, RadioCall::Speak},
        {"under attack 19.9 s ago", kAttack, kNone, 0, 100, 0, 80.1, false, RadioCall::Limited},
        {"under attack exactly 20 s ago", kAttack, kNone, 0, 100, 0, 80, false, RadioCall::Speak},
        {"same message 9.9 s ago", kOther, kOther, 90.1, 100, 0, 0, false, RadioCall::LimitedAfterStamp},
        {"same message exactly 10 s ago", kOther, kOther, 90, 100, 0, 0, false, RadioCall::Speak},
        {"other message 1 s ago", kOther, kOut, 99, 100, 0, 0, false, RadioCall::Speak},
        {"target ack repeats", kAck, kAck, 99, 100, 0, 0, false, RadioCall::Speak},
        {"move blocked repeats", kBlocked, kBlocked, 99, 100, 0, 0, false, RadioCall::Speak},
        {"illegal order repeats", kIllegal, kIllegal, 99, 100, 0, 0, false, RadioCall::Speak},
    };
    for (const auto& r : radio) {
        CAPTURE(r.name);
        CHECK(radioCallLimited(r.msg, r.last, r.lastTime, r.now, r.contact, r.underFire, r.out, ids) == r.want);
    }
    for (const bool alive : {false, true})
        for (const bool enemy : {false, true})
            for (const bool refit : {false, true})
                for (const bool buddy : {false, true})
                    CHECK(repairOffered(alive, enemy, refit, buddy) == (alive && !enemy && (refit || buddy)));
    CHECK(bayOffered(1.0f, true));
    CHECK_FALSE(bayOffered(0.0f, true));
    CHECK_FALSE(bayOffered(1.0f, false));
    // objective, repair complete, voices free, objective waiting
    CHECK(bettyLine(false, false, true, false) == BettyLine::Play);
    CHECK(bettyLine(true, false, true, false) == BettyLine::Play);
    CHECK(bettyLine(true, false, false, false) == BettyLine::Wait);
    CHECK(bettyLine(true, false, false, true) == BettyLine::Wait);   // a newer objective line replaces an older one
    CHECK(bettyLine(false, false, false, false) == BettyLine::Drop);
    CHECK(bettyLine(false, true, true, true) == BettyLine::Play);
    CHECK(bettyLine(false, true, false, false) == BettyLine::Wait);
    CHECK(bettyLine(false, true, false, true) == BettyLine::Drop);   // a waiting objective line stays
}

TEST_CASE("order feedback/rules: accept click, purchase sound, salvage refusal") {
    using namespace mc2::feedback;
    CHECK(acceptClickPlays(true));
    CHECK_FALSE(acceptClickPlays(false));
    CHECK(purchaseSound(true) == PurchaseSound::Select);
    CHECK(purchaseSound(false) == PurchaseSound::Refused);
    CHECK(salvageRefusalPlays(false, true));
    CHECK_FALSE(salvageRefusalPlays(false, false));
    CHECK_FALSE(salvageRefusalPlays(true, true));
    CHECK_FALSE(salvageRefusalPlays(true, false));
}
