#pragma once
#include "lockstep.h"
#include <chrono>
#include <functional>
#include <optional>
#include <string>
namespace mc2::net {
struct SessionStopped {};
// Why a lobby match ended early, as the player reads it at the main menu. Self = this player chose Leave: no sentence.
enum class StopReason { Lost, Left, Desync, Version, Fault, Self };
struct StopNotice {
    StopReason reason = StopReason::Fault;
    std::string log;   // absolute path of the match's trace, read before the private match folder is given back
    std::chrono::steady_clock::time_point at{};
};
StopReason stopReason(std::string_view error, std::uint32_t peerCloseCode);   // unknown texts are Fault
const char* stopReasonId(StopReason reason);                                  // the word in the [MP_STOP v1] row
std::string stopSentence(const StopNotice& notice);
// Set by every stop of a lobby match and by nothing else, handed out once. Empty behind a caught SessionStopped means: a --host/--join or
// headless run, which ends the program with exit code 3 as before.
std::optional<StopNotice> takeStopNotice();
[[noreturn]] void leaveMatch();   // tells the other player "left" and throws SessionStopped; no fault, so not through stop()
int exitStatus();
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
