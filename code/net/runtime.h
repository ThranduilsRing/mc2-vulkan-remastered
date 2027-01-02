#pragma once
#include "lockstep.h"
#include <chrono>
#include <functional>
#include <optional>
#include <string>
namespace mc2::net {
struct SessionStopped { std::string reason; };   // empty: a Leave, which has no fault to name
// Why a lobby match ended early, as the player reads it at the main menu. Self = this player chose Leave: no sentence.
inline constexpr const char* unconfirmedOutcome = "MP final outcome not confirmed by the other player";
enum class StopReason { Lost, Left, Desync, Version, Fault, Self, LoadStall, PeerStall, Unconfirmed };
struct StopNotice {
    StopReason reason = StopReason::Fault;
    std::string log;   // absolute path of the match's trace, read before the private match folder is given back
    std::chrono::steady_clock::time_point at{};
    std::string peerName;   // the other player's display name from the handshake; empty = "the other player"
    std::string refusal;    // the hello's own sentence ("The two players ..."), shown as it is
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
void openLobby(bool host, std::string_view endpoint, std::string_view mission, std::string_view playerName = {});
// Internet play: a lobby whose socket is bound but connects to nobody until the meeting (InternetMatch) found the other player.
void openMeetingLobby(bool host, std::string_view mission, std::string_view playerName = {});
class InternetNat;
InternetNat& internetNat();   // the lobby's session as the meeting uses it; MC2_MP_STUN=loopback for two copies on one PC
std::string internetBuildText();   // 16 hex digits of rules number and changed switches (simListKey): a hint, the hello decides
void closeLobby();
const LobbyState& lobbyState();
bool lobbyConnected();
std::uint32_t lobbyRtt();   // read only: the measured round trip in ms of the room's link; 0 while nothing is measured
void pumpLobby();
void lobbyReady(bool value);
// The mounted packs of this PC as "name=version;" (cleanPacks); the next hello carries them so the room can name the one that differs.
void setLocalPacks(std::string_view packs);
void lobbyStart();
// Host: another mission or other rules for the room; both ready marks go.
void lobbyChange(std::string_view mission, LobbyState::Rules rules);
// The result page was closed after an agreed end: the lobby is back with the same player, the same files and the same link.
// False when the link did not stay (the main menu follows as before).
bool enterRoom();
std::string takeLobbyStart();
void onLobbyStart(void (*hook)());   // called when takeLobbyStart returns a mission: the page closes what it started
bool active();
MissionOrigin missionOrigin();   // the enum is in match_end.h
bool& lobbyVisible();
inline bool lobbyFrontEndEligible(bool drawBackground) { return drawBackground; }
void endMission();
bool coopSeats();   // this mission has two seats with an own commander each
bool coopFixture();   // the two-seat proof fixture (--coop-offline-seat): one game plays both seats
bool coopUnproven();   // --coop-unproven, never in a lobby match
void refuseCoopStart(std::string_view mission, int eligible);   // co-op only, after the split: stops with the sentence of a refused start
void agreeSeats(std::uint32_t partCommanderMask);   // co-op only: picks the guest's commander from the mission's parts, or stops
std::uint32_t localSlot();
// Hex digest of the simulation files a match would compare (the same list and file rules, every file by its digest, the mod files
// as one manifest per owner), for a recording made outside a match. Throws std::runtime_error; touches no match state.
std::string replayContent(std::size_t& files, std::uint64_t& bytes);
// "difficulty=N ammo=N los=N aoe=N phong=N view=N fov=X": the match rules of this PC, read where a lobby hello reads them.
std::string replayMatchText();
void beginMission(std::string_view mission, std::uint32_t seed);
void missionLoadCheckpoint();
std::uint32_t rosterTarget(); // --mp-roster N: co-op proof tops the Team 0 roster up to N movers (0 = mission as authored)
using GroupLookup = std::function<std::vector<sim::ObjectRef>(std::uint32_t group)>; // commander group -> its movers' order recipients
void setGroupLookup(GroupLookup lookup);
// One row per roster index, read from the game when a trace row or an own-order script row needs it. usable = exists, not destroyed,
// awake, on the GUI, not disabled, can move: only usable units get a test order (a hidden unit would wake up).
struct UnitInfo { std::uint32_t part = 0; bool mech = true, usable = false, selected = false; float x = 0, y = 0; std::uint32_t handle = 0, watch = 0; bool onBar = false; };   // handle and watch: the runtime form of a reference to the unit
using UnitLookup = std::function<std::vector<UnitInfo>()>;
void setUnitLookup(UnitLookup lookup);
void setRoster(std::vector<sim::ObjectRef> roster, std::vector<std::uint32_t> watchIds, std::vector<std::uint32_t> slots = {});   // slots: the owner of each unit (co-op seats); empty = the lance split by count
void combatEvent(std::string_view event, std::uint32_t attacker, std::uint32_t target, float damage);
bool owns(sim::ObjectRef ref, std::uint32_t slot);
void setStartUnits(std::vector<StartUnit> units);   // the movers the match started with (Mission::start), for the result box
const std::vector<StartUnit>& startUnits();
void startUnitRemoved(std::uint32_t watchId, bool down, int kills);   // Mission::removeMover, before the mover is freed
std::uint32_t unitSlot(std::uint32_t watchId);   // the roster slot that commands this unit
bool selectable(std::uint32_t watchId); // false only for a co-op roster mover the local slot does not own (selection UI)
bool selectable(std::uint32_t watchId, int commanderId); // the same, asked by the unit's own commander: with seats that commander decides
bool submitLocal(sim::OrderEnvelope envelope);
using PlayerSubmit = std::function<bool(sim::OrderEnvelope)>;
using TargetLookup = std::function<std::optional<sim::ObjectRef>(std::uint32_t)>;
bool submitScriptOrder(sim::OrderEnvelope envelope, const PlayerSubmit& submit);
void bindQueue(sim::TacticalOrderQueue& queue, std::unique_ptr<sim::OrderAdmissionValidator> validator, PlayerSubmit submit, TargetLookup target);
bool prepareTick(bool due = true);
bool waitingForPeer();
// A lost link has paused the match (up to 60 s): no step starts, the picture, the camera and Leave go on. The text for the screen.
bool recoveryPaused();
std::string waitingText();
const std::string& matchPlayerName(bool host);   // the names of the waiting room, kept for the match; display only
bool submissionReady();   // true outside a match; in one, only once the link is up and the lockstep gate exists (an earlier order would vanish)
// An MP match never reads the local ESC key: the request travels with the next sealed batch and both peers see the same
// agreed step (movieSkipAgreed, polled between prepareTick and the sim step). Solo play keeps its own path.
bool requestMovieSkip();
bool movieSkipAgreed();
std::uint64_t nextTick();
void stateHashes(std::uint64_t tick, const StateHash& values);
// One `T <last H tick> Won|Lost|Draw` trace row per mission, after the final H row; the end goes to the other game with it.
void missionEnded(Outcome outcome);
inline void missionEnded(bool won) { missionEnded(won ? Outcome::Won : Outcome::Lost); }
// The agreed end, pumped once a frame after the T row (Mission::update runs only the frame part meanwhile): true once both games
// finished the last step, the link is gone or 5 s have passed; every packet the test delay holds is sent first. A different
// last hash or outcome stops the match here, on both games.
bool pumpMissionEnd();
// A scripted `<step> 0 end win|loss|draw` row (proof runs) ends the mission through this callback, on both games at the same step.
using EndMission = std::function<void(Outcome)>;
void setEndMission(EndMission callback);
bool missionOver(); // The agreed end is over (headless peers quit on it: no results screen to leave); kept until the next mission.
void objectiveRow(std::string_view statuses); // Trace-only `OBJ <tick> <one char per objective>` row when it changes (progress evidence; never hashed).
}
