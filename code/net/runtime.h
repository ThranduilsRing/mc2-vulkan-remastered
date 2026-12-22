#pragma once
#include "lockstep.h"
#include <functional>
#include <chrono>
#include "../tick_commit.h"
namespace mc2::net {
struct SessionStopped {};
int exitStatus();
enum class StopReason { Lost, Fault, Left, Desync, Versions };
struct StopNotice {
    std::string reason, log;
    StopReason kind = StopReason::Fault;
    std::chrono::steady_clock::time_point stopped = std::chrono::steady_clock::now();
    bool announced = false;
    std::size_t unitsBefore = 0, unitsAfter = 0;
};
StopReason stopReason(std::string_view reason, CloseReason peer = CloseReason::Lost);
const char* stopReasonId(StopReason reason);
std::string stopSentence(const StopNotice& notice);
std::optional<StopNotice>& menuStopNotice();
void leaveMatch();
void pollClosingSessions();
// Main-thread only, after the tick Scope unwinds; queued callbacks own mission pointers.
template<class Destroy, class Reset, class Start>
void returnMatchToMenu(bool& quickStart, Destroy destroy, Reset reset, Start start) {
    tick::commitTickQueues();
    destroy();
    quickStart = false;
    reset();
    start();
}
struct OptionsAction { bool open, runMission; };
constexpr OptionsAction optionsAction(bool requested, bool pageOpen, bool match, bool lobby) {
    const bool open = requested && !match && !lobby;
    return {open, !open && (!pageOpen || match || lobby)};
}
struct OptionsNotice {
    bool wasDown = false;
    double until = 0;
    bool update(bool down, bool blocked, double now) {
        if (down && !wasDown && blocked) until = now + 3;
        wasDown = down;
        return blocked && now < until;
    }
};
enum class EscapeAction { None, SkipMovie, AskLeave, Stay };
struct LeaveInput {
    bool wasDown = false, skipAsked = false, question = false;
    EscapeAction update(bool down, bool movie, bool orderMenu) {
        const bool edge = down && !wasDown;
        wasDown = down;
        if (!movie) skipAsked = false;
        if (!edge || orderMenu) return EscapeAction::None;
        if (question) { question = false; return EscapeAction::Stay; }
        if (movie && !skipAsked) { skipAsked = true; return EscapeAction::SkipMovie; }
        question = true;
        return EscapeAction::AskLeave;
    }
};
LeaveInput& leaveInput();
std::optional<StopNotice> takeStopNotice();
[[noreturn]] void stop(std::string_view reason);
// Wire sequence counts every agreed command; queue sequence counts admissions.
std::expected<sim::OrderReceipt, sim::OrderError> admitAgreedOrder(sim::TacticalOrderQueue&,
    sim::OrderEnvelope, const sim::OrderAdmissionValidator&);
// The endpoint a --host/--join command-line flag names: the next argument, or every interface for a bare --host.
std::string endpointArgument(bool host, std::optional<std::string_view> following);
void configure(int argc, char** argv);
void redirectLogs();
void openLobby(bool host, std::string_view endpoint, std::string_view mission);
void closeLobby();
const LobbyState& lobbyState();
bool lobbyConnected();
void pumpLobby();
void lobbyReady(bool value);
void lobbyStart();
std::string takeLobbyStart();
bool active();
enum class MissionOrigin { None, SinglePlayer, CommandLine, Lobby };
MissionOrigin missionOrigin();
bool& lobbyVisible();
inline bool lobbyFrontEndEligible(bool drawBackground) { return drawBackground; }
void endMission();
std::uint32_t localSlot();
void beginMission(std::string_view mission, std::uint32_t seed);
std::uint32_t rosterTarget(); // --mp-roster N: co-op proof tops the Team 0 roster up to N movers (0 = mission as authored)
using GroupLookup = std::function<std::vector<sim::ObjectRef>(std::uint32_t group)>; // commander group -> its movers' order recipients
void setGroupLookup(GroupLookup lookup);
void setRoster(std::vector<sim::ObjectRef> roster, std::vector<std::uint32_t> watchIds);
void combatEvent(std::string_view event, std::uint32_t attacker, std::uint32_t target, float damage);
bool owns(sim::ObjectRef ref, std::uint32_t slot);
bool selectable(std::uint32_t watchId); // false only for a co-op roster mover the local slot does not own (selection UI)
bool submitLocal(sim::OrderEnvelope envelope);
using PlayerSubmit = std::function<bool(sim::OrderEnvelope)>;
using TargetLookup = std::function<std::optional<sim::ObjectRef>(std::uint32_t)>;
bool submitScriptOrder(sim::OrderEnvelope envelope, const PlayerSubmit& submit);
void bindQueue(sim::TacticalOrderQueue& queue, std::unique_ptr<sim::OrderAdmissionValidator> validator, PlayerSubmit submit, TargetLookup target);
bool prepareTick(bool due = true);
bool waitingForPeer();
// An MP match never reads the local ESC key: the request travels with the next sealed batch and both peers see the same
// agreed step (movieSkipAgreed, polled between prepareTick and the sim step). Solo play keeps its own path.
bool requestMovieSkip();
bool movieSkipAgreed();
std::uint64_t nextTick();
void stateHashes(std::uint64_t tick, const StateHash& values);
void missionEnded(bool won); // One `T <last H tick> Won|Lost` trace row per mission, after the final H row.
bool missionOver(); // The mission-end row has been written (headless peers quit on it: no results screen to leave).
void objectiveRow(std::string_view statuses); // Trace-only `OBJ <tick> <one char per objective>` row when it changes (progress evidence; never hashed).
}
