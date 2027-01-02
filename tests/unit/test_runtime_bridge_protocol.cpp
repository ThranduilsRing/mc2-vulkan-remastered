#include "doctest.h"
#include "../../GameOS/gameos/runtime_bridge_protocol.h"
#include "../../code/runtime_observation_scope.h"
#include "../../3rdparty/include/nlohmann/json.hpp"

namespace {
using Json = nlohmann::json;
constexpr const char* session = "12345678-1234-1234-1234-123456789abc";
Json request() {
    return {{"version", 1}, {"session", session}, {"type", "subscribe"}, {"hz", 2},
            {"streams", {"runtime.observation", "mover.transform"}}};
}
}
TEST_CASE("runtime_bridge/wire length is big endian and bounded") {
    const auto header = mc2::bridge::frameHeader(0x01020304);
    CHECK(header[0] == 1);
    CHECK(header[3] == 4);
    CHECK(mc2::bridge::frameSize(header.data()) == 0x01020304);
    CHECK(mc2::bridge::maxFrameBytes == 1024 * 1024);
}
TEST_CASE("runtime_bridge/session requires a GUID") {
    CHECK(mc2::bridge::validSession(session));
    CHECK_FALSE(mc2::bridge::validSession(""));
    CHECK_FALSE(mc2::bridge::validSession("localhost:1234"));
    CHECK_FALSE(mc2::bridge::validSession("zzzzzzzz-1234-1234-1234-123456789abc"));
}
TEST_CASE("runtime_bridge/subscriptions authenticate version session rate and streams") {
    using namespace mc2::bridge;
    auto message = request();
    auto subscription = subscribe(message.dump(), session);
    REQUIRE(subscription);
    CHECK(subscription->hz == 2);
    CHECK(subscription->state);
    CHECK(subscription->movers);
    for (const auto& bad : {Json(0), Json(31), Json(-1), Json("2"), Json(nullptr)}) {
        message = request(); message["hz"] = bad;
        CHECK_FALSE(subscribe(message.dump(), session));
    }
    message = request(); message["version"] = 2;
    CHECK_FALSE(subscribe(message.dump(), session));
    message = request(); message["session"] = "stale-session";
    CHECK_FALSE(subscribe(message.dump(), session));
    message = request(); message["streams"] = {"eval"};
    CHECK_FALSE(subscribe(message.dump(), session));
    for (const char* command : {"pause", "resume", "stop", "eval", "teleport"}) {
        message = request(); message["type"] = command;
        CHECK_FALSE(subscribe(message.dump(), session));
    }
    message = request(); message["streams"] = Json::array();
    subscription = subscribe(message.dump(), session);
    REQUIRE(subscription);
    CHECK_FALSE(subscription->state);
    CHECK_FALSE(subscription->movers);
    CHECK_FALSE(subscribe("{", session));
}
namespace {
Json commandMessage(const char* cmd) {
    return {{"version", 1}, {"session", session}, {"type", "command"}, {"cmd", cmd}};
}
}
TEST_CASE("runtime_bridge/commands parse into the closed enum") {
    using namespace mc2::bridge;
    auto message = commandMessage("pause");
    auto parsed = parseCommand(message.dump(), session);
    REQUIRE(parsed.command);
    CHECK(parsed.command->kind == CommandKind::Pause);
    CHECK(parseCommand(commandMessage("resume").dump(), session).command->kind == CommandKind::Resume);
    message = commandMessage("step"); message["n"] = 7;
    parsed = parseCommand(message.dump(), session);
    REQUIRE(parsed.command);
    CHECK(parsed.command->kind == CommandKind::Step);
    CHECK(parsed.command->steps == 7);
    message = commandMessage("set_speed"); message["speed"] = 2.5;
    parsed = parseCommand(message.dump(), session);
    REQUIRE(parsed.command);
    CHECK(parsed.command->kind == CommandKind::SetSpeed);
    CHECK(parsed.command->speed == 2.5f);
}
TEST_CASE("runtime_bridge/commands reject unknown, malformed and out-of-range input") {
    using namespace mc2::bridge;
    for (const char* name : {"eval", "abl", "teleport", "stop", "PAUSE", ""}) {
        const auto parsed = parseCommand(commandMessage(name).dump(), session);
        CHECK_FALSE(parsed.command);
        CHECK(parsed.error == "unknown_command");
    }
    for (const auto& bad : {Json(0), Json(-3), Json(100001), Json(1.5), Json("3"), Json(nullptr)}) {
        auto message = commandMessage("step"); message["n"] = bad;
        CHECK(parseCommand(message.dump(), session).error == "bad_argument");
    }
    CHECK(parseCommand(commandMessage("step").dump(), session).error == "bad_argument");
    for (const auto& bad : {Json(0.1), Json(4.5), Json(0), Json("2"), Json(nullptr)}) {
        auto message = commandMessage("set_speed"); message["speed"] = bad;
        CHECK(parseCommand(message.dump(), session).error == "bad_argument");
    }
    auto message = commandMessage("pause"); message["session"] = "stale";
    CHECK(parseCommand(message.dump(), session).error == "bad_message");
    message = commandMessage("pause"); message["type"] = "subscribe";
    CHECK(parseCommand(message.dump(), session).error == "bad_message");
    message = commandMessage("pause"); message["cmd"] = 5;
    CHECK(parseCommand(message.dump(), session).error == "bad_message");
    CHECK(parseCommand("{", session).error == "bad_message");
}
TEST_CASE("runtime_bridge/control pause holds, step is bounded and consumed, resume clears") {
    using namespace mc2::bridge;
    Control control;
    CHECK_FALSE(control.paused());
    CHECK_FALSE(control.apply({CommandKind::Step, 3, 1.0f}));   // step only while paused
    CHECK(control.apply({CommandKind::Pause, 0, 1.0f}));
    CHECK(control.paused());
    CHECK(control.apply({CommandKind::Step, 6, 1.0f}));
    CHECK(control.takeSteps(4) == 4);
    CHECK(control.pendingSteps() == 2);
    CHECK(control.takeSteps(4) == 2);
    CHECK(control.takeSteps(4) == 0);
    CHECK(control.apply({CommandKind::Step, 5, 1.0f}));
    CHECK(control.apply({CommandKind::Resume, 0, 1.0f}));
    CHECK_FALSE(control.paused());
    CHECK(control.pendingSteps() == 0);
    float speed = 0;
    CHECK_FALSE(control.takeSpeed(speed));
    CHECK(control.apply({CommandKind::SetSpeed, 0, 2.0f}));
    CHECK(control.takeSpeed(speed));
    CHECK(speed == 2.0f);
    CHECK_FALSE(control.takeSpeed(speed));
    control.noteTicks(3); control.noteTicks(0);
    CHECK(control.ticks() == 3);
}
TEST_CASE("runtime_bridge/a pause never holds the tick clock of a multiplayer game") {
    CHECK(mc2::observation::bridgeHoldsClock(true, false));
    CHECK_FALSE(mc2::observation::bridgeHoldsClock(true, true));
    CHECK_FALSE(mc2::observation::bridgeHoldsClock(false, false));
}
TEST_CASE("runtime_bridge/line command accepts 1 to 512 bytes of one line") {
    using namespace mc2::bridge;
    auto parseText = [](const std::string& text) {
        auto message = commandMessage("line"); message["text"] = text;
        return parseCommand(message.dump(), session);
    };
    CHECK(parseText("").error == "bad_argument");
    CHECK(parseText("x").command->kind == CommandKind::Line);
    CHECK(parseText(std::string(maxLineBytes, 'a')).command->text.size() == maxLineBytes);
    CHECK(parseText(std::string(maxLineBytes + 1, 'a')).error == "bad_argument");
    CHECK(parseText("list\nquit").error == "bad_argument");
    CHECK(parseCommand(commandMessage("line").dump(), session).error == "bad_argument");
}
TEST_CASE("runtime_bridge/lines are queued only while a mission runs paused and idle, in order, and bounded") {
    using namespace mc2::bridge;
    Control control;
    uint64_t a = 0, b = 0;
    control.setMissionLive(true);
    CHECK(control.postLine("list", a) == "not_paused");
    control.apply({CommandKind::Pause});
    control.apply({CommandKind::Step, 3});
    CHECK(control.postLine("list", a) == "not_paused");
    CHECK(control.takeSteps(3) == 3);
    CHECK(control.postLine("list", a) == "not_paused");   // taken is not yet run
    for (int i = 0; i < 3; ++i) control.noteStepRan();
    control.setMissionLive(false);
    CHECK(control.postLine("list", a) == "not_paused");   // no mission: nobody would drain it
    control.setMissionLive(true);
    CHECK(control.postLine("first", a).empty());
    CHECK(control.postLine("second", b).empty());
    CHECK(a != b);
    uint64_t id = 0; std::string text;
    REQUIRE(control.takeLine(id, text));
    CHECK(id == a); CHECK(text == "first");
    control.answerLine(id, "ok", "n", "e");
    REQUIRE(control.takeLine(id, text));
    CHECK(id == b);
    control.answerLine(id, "blocked", "", "");
    LineAnswer answer;
    REQUIRE(control.takeAnswer(answer)); CHECK(answer.id == a); CHECK(answer.result == "ok");
    REQUIRE(control.takeAnswer(answer)); CHECK(answer.id == b);
    CHECK_FALSE(control.takeAnswer(answer));
    for (size_t i = 0; i < maxWaitingLines; ++i) CHECK(control.postLine("x", id).empty());
    CHECK(control.postLine("x", id) == "busy");
    control.apply({CommandKind::Resume});   // lines that never ran end as cancelled, one result each
    size_t cancelled = 0;
    while (control.takeAnswer(answer)) cancelled += answer.result == "cancelled";
    CHECK(cancelled == maxWaitingLines);
}
TEST_CASE("runtime_bridge/a step answers once, only after its own ticks ran or with cancelled") {
    using namespace mc2::bridge;
    Control control;
    StepDone done;
    control.apply({CommandKind::Pause});
    control.apply({CommandKind::Step, 4});
    const uint64_t first = control.lastStepId();
    CHECK(control.takeSteps(4) == 4);
    control.apply({CommandKind::Resume});      // the taken ticks still run and are owed
    for (int i = 0; i < 3; ++i) control.noteStepRan();
    CHECK_FALSE(control.takeStepDone(done));
    control.noteStepRan();
    REQUIRE(control.takeStepDone(done));
    CHECK(done.id == first); CHECK_FALSE(done.cancelled);
    control.apply({CommandKind::Pause});      // the next step is not finished by the leftovers of the last
    control.apply({CommandKind::Step, 4});
    const uint64_t second = control.lastStepId();
    CHECK(second != first);
    CHECK(control.takeSteps(4) == 4);
    control.noteStepRan();
    control.dropSteps(3);                      // a load or the mission's end cut the batch
    REQUIRE(control.takeStepDone(done));
    CHECK(done.id == second); CHECK(done.cancelled);
    CHECK_FALSE(control.takeStepDone(done));
    control.setMissionLive(true);              // a cut batch must not wedge lines
    uint64_t id = 0;
    CHECK(control.postLine("list", id).empty());
    control.apply({CommandKind::Step, 2});     // queued behind the line, never taken
    control.setMissionLive(false);             // mission destroyed
    REQUIRE(control.takeStepDone(done)); CHECK(done.cancelled);
    LineAnswer answer;
    REQUIRE(control.takeAnswer(answer)); CHECK(answer.result == "cancelled");
}
