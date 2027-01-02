// TECHSCRIPT-SPECIAL-DISPATCH-1A — trace-only dispatcher shell.
// TECHSCRIPT-SPECIAL-DISPATCH-1B — first real effect: Brain.CorePower false → POWERDOWN.
// TECHSCRIPT-SPECIAL-DISPATCH-1C — FSM-TODO surfacer: raw line scan for TODO comments.
// TECHSCRIPT-DISPATCH-1D — per-unit Var namespace + minimal store.
// DISPATCH-LOADER-RAW-1 — replace FitIniFile body reader with raw brace-block scanner
//   that correctly loads inline-quoted verb args (DO Var.Set "foo" 1).
//   FitIniFile fallback retained for legacy [BrainSpecial]/[Body]/DO0=... bracket form.
// TECHSCRIPT-CALL-CHAIN-1A — TechSpecial.Call chaining (parse + index + trace ONLY).
//   Gate: MC2_BRAIN_DISPATCH_CALL=1 (requires MC2_BRAIN_DISPATCH=1; warns + inert otherwise).
//   Index: parseBrainSpecialBody_RawScan populates a SpecialIndex (key→BrainSpecialBody*).
//   Dispatch: TechSpecial.Call "<key>" verb recurses into the named body (trace only).
//   Depth limit: 8 (kCallChainMaxDepth). Per-tick visited set (std::vector<std::string>).
//   executeSpecialBody_TraceOnly only traces chained bodies. executeSpecialBody_Apply runs a called
//   body like the root (orders, vars, IF, WAIT); its marks are kept per called Special.
//
// Gates: MC2_BRAIN_DISPATCH (parse+trace), MC2_BRAIN_DISPATCH_APPLY (effect layer, requires DISPATCH),
//        MC2_BRAIN_DISPATCH_FSM_TODO (FSM TODO surfacer, requires DISPATCH),
//        MC2_BRAIN_DISPATCH_VAR (per-unit Var store, requires DISPATCH, default OFF),
//        MC2_BRAIN_DISPATCH_CALL (call chaining, requires DISPATCH, default OFF).
//
// FORBIDDEN-CALL GUARD — executeSpecialBody_TraceOnly / executeSpecialBody_TraceOnlyChained (1A):
// Calls ONLY fprintf + loop + recursive chained dispatch. DOES NOT call setGeneralTacOrder
// or any order/movement function. Verified: no warrior pointer, no MechWarrior type here.
//
// RELAXED-CALL GUARD — executeSpecialBody_Apply (1B + UNITEJECT + COREGUARD + COREMOVETO + COREATTACK + UNITRETREAT):
// Permitted order calls: warrior->setGeneralTacOrder() for:
//   Brain.CorePower false                 → TACTICAL_ORDER_POWERDOWN
//   Unit.Eject (or alias coreEject)       → TACTICAL_ORDER_EJECT
//   OPORD.CoreGuard                       → TACTICAL_ORDER_GUARD
//   OPORD.CoreMoveTo x y z [params=N]     → TACTICAL_ORDER_MOVETO_POINT (NaN-coord soft-fail guard)
//   OPORD.CoreAttack <target_wid>         → TACTICAL_ORDER_ATTACK_OBJECT (triple-guard: bad-WID/self/friendly)
//   Unit.Retreat (or alias coreRetreat)   → TACTICAL_ORDER_WITHDRAW (no-arg, engine owns withdraw nav)
// All fire in the root body and, through TechSpecial.Call, in called bodies (executeSpecialBody_Apply).
// BRAIN-FSM-1K-A NOTE: Unit.SetState / Unit.SetStatePrev / Unit.InState / Unit.NotInState are NOT
// order calls — they write currentState/prevState fields or set stateGateOpen only.
// FSM verbs NEVER call setGeneralTacOrder. The relaxed_guard_doc checker count = 6 (unchanged).
// STILL FORBIDDEN: orderAttackObject (forbidden side-effects), setAttackTarget, setSituationOpenFire,
// setPlayerTacOrder, setAlarmTacOrder, requestHelp, requestTarget, calcTacOrder,
// coreMoveTo (the C++ Mover method, distinct from the OPORD DSL verb), setMainGoal,
// clearCurTacOrder, any movement/attack/OPORD-advance/commander function NOT listed above.
// DISPATCH-EFFECT-UNITRETREAT-1: Unit.Retreat + coreRetreat alias added (no-arg, pure once-guard).
// DISPATCH-INTENT-CLEARMOVEORDERS-1: clearMoveOrders() is a movement function and therefore
// FORBIDDEN in this dispatch function. Unit.ClearMoveOrders emits a CLEAR_MOVE intent ONLY;
// the single permitted warrior->clearMoveOrders() call lives in commitBrainIntents;
// clearMoveOrders must appear nowhere else.
// UNITQUERY-SETTARGETPRIORITY-1: same model for warrior->setTargetPriority() — the verb
// emits a TARGET_POLICY intent ONLY; the single permitted setTargetPriority() call lives in
// commitBrainIntents; the checker enforces it appears nowhere else in dispatch.
//
// FSM-TODO SCANNER (1C — scanFsmTodosFromFile):
// Calls ONLY std::ifstream + std::regex + fprintf. NO order functions, NO movement/attack/OPORD calls.
// Verified by inspection: no warrior pointer, no MechWarrior type, no tac-order writes.
//
// VAR HANDLER CONTRACT (1D — handleVarSet / handleVarGet):
// Calls ONLY store->set/store->get + fprintf/fflush. ZERO calls to setGeneralTacOrder
// or any order/movement/attack/OPORD function.
// Verified by inspection: no warrior pointer, no tac-order type, no slot writes.

#include "Platform/DataPath.hpp"
#include <optional>
#include "brain_execution_policy.h"
#include "brain_special_internal.h"
#include "brain_special_frame.h"
#include "dteam.h"   // MAX_CONTACTS_PER_TEAM: the length of every getContacts output array
#include "team.h"
#include "objective.h"
#include "terrain.h"
#include "techscript_mission.h"

#include <cmath>
#include <array>
#include "mc2fmt.h"
// ---------------------------------------------------------------------------
// TECHSCRIPT-CALL-CHAIN-1A: depth limit for TechSpecial.Call recursion.
// Corpus max observed depth = 2; limit set to 8 per recon recommendation.
static constexpr int kCallChainMaxDepth = 8;

// ---------------------------------------------------------------------------
// BRAINSPECIAL-ALIAS-1: gate + case-insensitive compare helper.
// Gate MC2_BRAIN_ALIAS (default OFF). When OFF every alias path below is a no-op
// and behavior is byte-identical to pre-slice (only the 5 hardcoded
// aliasToCanonical mappings apply, exactly as before).
static bool s_brainAliasGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// Forward declaration — defined after aliasToCanonical (used by the dispatch loops above it).
static const char* resolveVerbAliasToken(mc2::czstring verb, char out[256]);

// ASCII case-insensitive full-string compare (leaf TU — no engine str helpers).
static bool ciEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>((a[i] + 32)) : a[i];
        char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>((b[i] + 32)) : b[i];
        if (ca != cb) return false;
    }
    return true;
}

// specialIndexFind — linear-scan lookup by key (case-sensitive exact first).
// BRAINSPECIAL-ALIAS-1 (gate ON only): fallback passes resolve the per-block
// `alias = "..."` field (carver authors these, e.g. alias="Scenario.Main")
// and finally a case-insensitive key match (author shorthand).
// Returns pointer into idx for the found entry, or nullptr.
const SpecialIndexEntry* specialIndexFind(const SpecialIndex& idx, std::string_view key) {
    for (const SpecialIndexEntry& e : idx) {
        if (e.key == key)
            return &e;
    }
    if (s_brainAliasGate()) {
        for (const SpecialIndexEntry& e : idx) {
            if (!e.alias.empty() && ciEquals(e.alias, key))
                return &e;
        }
        for (const SpecialIndexEntry& e : idx) {
            if (ciEquals(e.key, key))
                return &e;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Gate helper for DISPATCH_CALL (TECHSCRIPT-CALL-CHAIN-1A).
static bool s_dispatchCallGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// ---------------------------------------------------------------------------
// Forward declaration for gate helper (defined after helpers, used by execute functions).
static bool s_dispatchVarGate();

// ---------------------------------------------------------------------------
// Gate helper for MC2_BRAIN_FSM (BRAIN-FSM-1K-A).
// Default OFF. When ON, FSM verbs (SetState/SetStatePrev/InState/NotInState)
// are active.  When OFF, FSM verb strings fall through to the isRecognizedVerb
// path (trace-only [BRAIN_DISPATCH] line) — byte-identical for brains without FSM verbs.
static bool s_brainFsmGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// ---------------------------------------------------------------------------
// Gate helper for MC2_BRAIN_FLOW (BRAINSPECIAL-FLOW-WAIT-1).
// Default OFF. When ON:
//   - the raw scanner collects WAIT / WAIT_UNTIL lines as verbs and keeps STOP as a
//     verb (gate OFF: WAIT lines are not DO-prefixed and STOP is a skipped sentinel —
//     pre-slice parse behavior, byte-identical);
//   - executeSpecialBody_Apply gates verbs after an unsatisfied WAIT/WAIT_UNTIL and
//     terminates the tick's body execution at STOP.
static bool s_brainFlowGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// ---------------------------------------------------------------------------
// Gate helper for MC2_BRAIN_PATROL (BRAIN-OPORD-COREPATROL-1).
// Default OFF. When ON, OPORD.CorePatrol parse + per-tick advance are active.
// NOTE: reads MC2_BRAIN_PATROL fresh per call (not cached) so harness _putenv works.
static bool s_brainPatrolGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// BRAIN-ENGAGE-1: MC2_BRAIN_ENGAGE gate (default OFF). When ON, Patrol/Guard runtimes with
// engageRadius>0 auto-acquire the nearest enemy in range and fire (tickEngageNearest).
// Read fresh per call (harness _putenv friendly), matching s_brainPatrolGate.
static bool s_brainEngageGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// BRAIN-COMMIT-PHASE-1 (GAP B): MC2_BRAIN_COMMIT_PHASE gate (default OFF).
// Mirrors warrior.cpp's s_brainCommitPhase / objmgr.cpp's s_commitPhaseGate.
// When ON, patrol-emitted intents must be left in pendingIntents for the deferred
// WID-ordered drain (objmgr.cpp) instead of being self-committed inline here.
static bool s_brainCommitPhaseEnabled() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// ---------------------------------------------------------------------------
// Recognized verb table for DISPATCH-1A.
// All other verbs produce [BRAIN_DISPATCH_UNKNOWN] trace.
static const char* const kRecognizedVerbs[] = {
    "Brain.CorePower",
    "Brain.CoreAttack",
    "Brain.CoreEject",   // BRAIN-ALIAS-COREVERBS-1: carver_v_enhanced alias → Unit.Eject
    "OPORD.CoreAttack",
    "OPORD.CoreGuard",
    "OPORD.CorePatrol",
    "OPORD.CoreMoveTo",
    "Unit.Retreat",
    "Unit.Eject",
    "Unit.ClearMoveOrders",   // DISPATCH-INTENT-CLEARMOVEORDERS-1: movement-queue scrub (intent-modelled)
    "UnitQuery.SetTargetpriority",  // UNITQUERY-SETTARGETPRIORITY-1: target-priority list write (intent)
    "HOLD",
    // BRAIN-FSM-1K-A: FSM state verbs (gate MC2_BRAIN_FSM, default OFF)
    "Unit.SetState",
    "Unit.SetStatePrev",
    "Unit.InState",
    "Unit.NotInState",
    // BRAIN-FSM-1K-B: conditional FSM transition (gate MC2_BRAIN_FSM, requires MC2_BRAIN_DISPATCH_VAR)
    "Unit.SetStateIf",
    // BRAINSPECIAL-FLOW-WAIT-1: flow-control verbs (gate MC2_BRAIN_FLOW; the scanner
    // only emits them when the gate is ON, so gate-OFF dispatch never sees them).
    "WAIT_UNTIL",
    "WAIT",
    "STOP",
    "IF",      // IF / ELSE IF / ELSE / ENDIF / LET are run by the flow gate like WAIT
    "ELSE",
    "ENDIF",
    "LET",
    nullptr  // sentinel
};

static bool isRecognizedVerb(mc2::czstring verb) {
    // Verbs are stored as full "verb arg..." tokens; match only the verb part
    // (up to the first whitespace) so "Brain.CorePower false" recognizes as
    // "Brain.CorePower" rather than falling through to UNKNOWN.
    for (int i = 0; kRecognizedVerbs[i] != nullptr; ++i) {
        size_t n = std::strlen(kRecognizedVerbs[i]);
        if (std::strncmp(verb, kRecognizedVerbs[i], n) == 0 &&
            (verb[n] == '\0' || verb[n] == ' ' || verb[n] == '\t'))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// parseCallVerbKey — parse the quoted key from a TechSpecial.Call verb string.
// Supports:  TechSpecial.Call "key"   (double-quoted)
//            TechSpecial.Call [key]   (bracket-quoted, FIT-safe)
// outKey must be at least 128 chars.
// Returns true on success, false on malformed input (missing delimiter, empty key).
static bool parseCallVerbKey(mc2::czstring verbStr, char outKey[128]) {
    outKey[0] = '\0';
    // Skip "TechSpecial.Call" prefix.
    static const char kPrefix[] = "TechSpecial.Call";
    const size_t kPrefixLen = sizeof(kPrefix) - 1;
    if (std::strncmp(verbStr, kPrefix, kPrefixLen) != 0)
        return false;
    const char* p = verbStr + kPrefixLen;
    // Skip whitespace.
    while (*p == ' ' || *p == '\t') ++p;
    // Detect delimiter.
    char closeDelim = '\0';
    if (*p == '"')       { closeDelim = '"'; }
    else if (*p == '[')  { closeDelim = ']'; }
    else                  return false;
    ++p; // skip open delimiter
    const char* keyStart = p;
    const char* keyEnd   = std::strchr(p, closeDelim);
    if (!keyEnd) return false;
    size_t keyLen = static_cast<size_t>((keyEnd - keyStart));
    if (keyLen == 0) return false;
    keyLen = std::min<decltype(keyLen)>(keyLen, 127);
    std::strncpy(outKey, keyStart, keyLen);
    outKey[keyLen] = '\0';
    return true;
}

bool ModOwnerHasCapability(std::string_view dataPath, std::string_view capability);   // mclib/file.h
namespace mc2::brainpolicy { bool networkMatch(); }                                    // brain_execution_policy.cpp

// ---------------------------------------------------------------------------
// TechScript messages: one writer for every load and run message.
static std::vector<std::string>& techScriptMessageList() {
    static std::vector<std::string> list;
    return list;
}
static std::vector<std::string>& techScriptStrictFiles() {
    static std::vector<std::string> files;
    return files;
}
// Unknown words already reported this mission (one report per script line).
static std::vector<std::string>& techScriptUnknownSeen() {
    static std::vector<std::string> seen;
    return seen;
}

void techScriptMessage(std::string_view file, int line, std::string_view reason, std::string_view specialKey) {
    std::string m(file);
    if (line > 0) m += "(" + std::to_string(line) + ")";
    m += ": ";
    m += reason;
    if (!specialKey.empty()) { m += " [in Special \""; m += specialKey; m += "\"]"; }
    std::vector<std::string>& list = techScriptMessageList();
    if (list.size() < 256) list.push_back(m);
    std::fprintf(stderr, "%s\n", m.c_str());
    std::fflush(stderr);
}
const std::vector<std::string>& techScriptMessages() { return techScriptMessageList(); }
void techScriptMessagesClear() {
    techScriptMessageList().clear();
    techScriptUnknownSeen().clear();
}
void techScriptMarkStrict(std::string_view file) { techScriptStrictFiles().emplace_back(file); }

static bool techScriptFileIsStrict(std::string_view file) {
    // Strictness follows the file's owner, not which AI setting enabled execution. Never in a network
    // match (the capability is local mod metadata; the execution policy applies the same rule). The mod
    // owns the mission when it owns the mission file, this file or its _ai.fit sidecar.
    if (!mc2::brainpolicy::networkMatch()) {
        if (ModOwnerHasCapability(file, "techscript")) return true;
        std::string stem(file);
        const std::string_view suffix = "_specials.fit";
        if (stem.size() > suffix.size() && stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0) {
            stem.resize(stem.size() - suffix.size());
            if (ModOwnerHasCapability(stem + ".fit", "techscript") || ModOwnerHasCapability(stem + "_ai.fit", "techscript"))
                return true;
        }
    }
    for (const std::string& f : techScriptStrictFiles())
        if (f == file) return true;
    return false;
}

// Run-time unknown word: once per script line and mission, not once per step.
static void reportUnknownVerb(const BrainSpecialBody& body, size_t idx, const char* verb) {
    const bool have = idx < body.where.size();
    std::string key = have ? body.where[idx].file + ":" + std::to_string(body.where[idx].line) : std::string(verb);
    std::vector<std::string>& seen = techScriptUnknownSeen();
    for (const std::string& s : seen)
        if (s == key) return;
    seen.push_back(key);
    const std::string reason = std::string("[BRAIN_DISPATCH_UNKNOWN] unknown word: ") + verb;
    if (have) techScriptMessage(body.where[idx].file, body.where[idx].line, reason);
    else      techScriptMessage("specials", 0, reason);
}

// True when the first word of a DO line names a bridge command (order 1986).
static bool isBridgeVerbToken(mc2::czstring verb) {
    char word[96];
    size_t n = 0;
    while (verb[n] && verb[n] != ' ' && verb[n] != '\t' && n < sizeof(word) - 1) { word[n] = verb[n]; ++n; }
    word[n] = '\0';
    return techscript::bridgeFind(word) != nullptr;
}

// ---------------------------------------------------------------------------
// executeSpecialBody_TraceOnlyChained
//
// TECHSCRIPT-CALL-CHAIN-1A: recursive verb-stream trace for called bodies.
//
// FORBIDDEN-CALL CONTRACT:
//   This function calls ONLY fprintf + fflush + loop + recursive calls to itself.
//   NO setGeneralTacOrder, NO order/movement/attack function.
//   NO effects executed on chained bodies (1A: trace only; 1B will add effect dispatch).
//   Brain.CorePower false in a CALLED body is traced but does NOT call setGeneralTacOrder.
//   This is PURE VERB-STREAM COMPOSITION.
//   Verified by inspection: no warrior pointer, no MechWarrior type, no TacticalOrder.
void executeSpecialBody_TraceOnlyChained(const BrainSpecialBody& body,
                                          int wid,
                                          const SpecialIndex& index,
                                          int depth,
                                          std::vector<std::string>& visited,
                                          mc2::czstring fromKey,
                                          VarStore* varStore)
{
    // Trace each verb in the called body with depth marker.
    for (size_t vi = 0; vi < body.verbs.size(); ++vi) {
        const std::string& verb = body.verbs[vi];
        const char* vp = verb.c_str();
        // BRAINSPECIAL-ALIAS-1: resolve for MATCHING only; trace lines keep the
        // original author spelling (vp). No-op when MC2_BRAIN_ALIAS is OFF.
        char aliasBuf[256];
        const char* vpr = resolveVerbAliasToken(vp, aliasBuf);

        // Handle nested TechSpecial.Call within a called body.
        if (std::strncmp(vpr, "TechSpecial.Call", 16) == 0 &&
            (vpr[16] == ' ' || vpr[16] == '\t' || vpr[16] == '\0')) {
            char callKey[128];
            if (!parseCallVerbKey(vpr, callKey)) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=<parse-fail> depth=%d wid=%d\n",
                             fromKey, depth, wid);
                std::fflush(stderr);
                continue;
            }
            // Depth limit check.
            if (depth >= kCallChainMaxDepth) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_DEPTH] depth=%d max=%d wid=%d\n",
                             depth, kCallChainMaxDepth, wid);
                std::fflush(stderr);
                continue;
            }
            // Cycle guard.
            for (const std::string& vis : visited) {
                if (vis == callKey) {
                    std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_CYCLE] from=%s to=%s depth=%d wid=%d\n",
                                 fromKey, callKey, depth, wid);
                    std::fflush(stderr);
                    goto next_verb_chained;
                }
            }
            {
                // Resolve key.
                const SpecialIndexEntry* target = specialIndexFind(index, callKey);
                if (!target) {
                    std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=%s wid=%d\n",
                                 fromKey, callKey, wid);
                    std::fflush(stderr);
                    continue;
                }
                // Emit call trace, recurse.
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL] from=%s to=%s depth=%d wid=%d\n",
                             fromKey, callKey, depth + 1, wid);
                std::fflush(stderr);
                visited.push_back(callKey);
                executeSpecialBody_TraceOnlyChained(target->body, wid, index,
                                                    depth + 1, visited, callKey, varStore);
                visited.pop_back();
            }
            next_verb_chained:;
            continue;
        }

        // Var.* handling (when DISPATCH_VAR=1) — reuse the 1D handlers.
        if (s_dispatchVarGate() && varStore) {
            if (std::strncmp(vpr, "Var.Set", 7) == 0 || std::strncmp(vpr, "Var.Get", 7) == 0) {
                char key[32], value[32];
                uint8_t scope = 0;
                bool ok = parseVarVerb(vpr, key, value, &scope);
                if (!ok) {
                    std::fprintf(stderr, "[BRAIN_DISPATCH_VAR_PARSE_FAIL] verb=%s wid=%d depth=%d (malformed)\n",
                                 vp, wid, depth);
                    std::fflush(stderr);
                    continue;
                }
                bool isSet = (std::strncmp(vpr, "Var.Set", 7) == 0);
                if (isSet) handleVarSet(key, value, scope, varStore, wid);
                else       handleVarGet(key, scope, varStore, wid);
                continue;
            }
        }

        // Standard verb trace with depth.
        // NOTE: Brain.CorePower false in a CALLED body traces as recognized but
        // does NOT call setGeneralTacOrder (1A: no chained effects; deferred to 1B).
        if (isRecognizedVerb(vpr)) {
            std::fprintf(stderr, "[BRAIN_DISPATCH] depth=%d verb=%s wid=%d\n", depth, vp, wid);
        } else if (isBridgeVerbToken(vpr)) {
            std::fprintf(stderr, "[BRAIN_DISPATCH] depth=%d verb=%s wid=%d (bridge word: a called body is traced, not run)\n", depth, vp, wid);
        } else {
            reportUnknownVerb(body, vi, vp);
        }
        std::fflush(stderr);
    }
}

// ---------------------------------------------------------------------------
// executeSpecialBody_TraceOnly
//
// FORBIDDEN-CALL CONTRACT: this function body contains ONLY fprintf + fflush
// + loop + string comparison + (when DISPATCH_VAR=1) store->set/get via handleVarSet/Get
// + (when DISPATCH_CALL=1) recursive executeSpecialBody_TraceOnlyChained.
// No tac-order writes. No movement/attack orders. No state writes to warrior or mission.
// Verified by inspection: no warrior pointer, no MechWarrior type, no
// setGeneralTacOrder / setPlayerTacOrder / setAlarmTacOrder / requestHelp /
// requestTarget / clearCurTacOrder / setMainGoal / calcTacOrder / coreMoveTo.
void executeSpecialBody_TraceOnly(const BrainSpecialBody& body, int wid, VarStore* varStore,
                                   const SpecialIndex* index, mc2::czstring callerKey) {
    const bool varGate  = s_dispatchVarGate();
    const bool callGate = s_dispatchCallGate() && (index != nullptr);

    // Per-tick visited set for cycle guard (CALL-CHAIN-1A).
    // Created here (root dispatch); passed into chained calls by reference.
    std::vector<std::string> visited;
    if (callerKey && callerKey[0] != '\0')
        visited.push_back(std::string(callerKey));

    for (size_t vi = 0; vi < body.verbs.size(); ++vi) {
        const std::string& verb = body.verbs[vi];
        const char* vp = verb.c_str();
        // BRAINSPECIAL-ALIAS-1: resolve for MATCHING only; trace lines keep the
        // original author spelling (vp). No-op when MC2_BRAIN_ALIAS is OFF.
        char aliasBuf[256];
        const char* vpr = resolveVerbAliasToken(vp, aliasBuf);

        // CALL-CHAIN-1A: TechSpecial.Call "<key>" handling.
        if (callGate && std::strncmp(vpr, "TechSpecial.Call", 16) == 0 &&
            (vpr[16] == ' ' || vpr[16] == '\t' || vpr[16] == '\0')) {
            char callKey[128];
            if (!parseCallVerbKey(vpr, callKey)) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=<parse-fail> wid=%d\n",
                             callerKey ? callerKey : "root", wid);
                std::fflush(stderr);
                continue;
            }
            // Depth limit (root call = depth 1).
            if (kCallChainMaxDepth < 1) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_DEPTH] depth=1 max=%d wid=%d\n",
                             kCallChainMaxDepth, wid);
                std::fflush(stderr);
                continue;
            }
            // Cycle guard.
            bool cycle = false;
            for (const std::string& vis : visited) {
                if (vis == callKey) { cycle = true; break; }
            }
            if (cycle) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_CYCLE] from=%s to=%s depth=1 wid=%d\n",
                             callerKey ? callerKey : "root", callKey, wid);
                std::fflush(stderr);
                continue;
            }
            // Resolve key.
            const SpecialIndexEntry* target = specialIndexFind(*index, callKey);
            if (!target) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=%s wid=%d\n",
                             callerKey ? callerKey : "root", callKey, wid);
                std::fflush(stderr);
                continue;
            }
            // Emit call trace, then recurse.
            std::fprintf(stderr, "[BRAIN_DISPATCH_CALL] from=%s to=%s depth=1 wid=%d\n",
                         callerKey ? callerKey : "root", callKey, wid);
            std::fflush(stderr);
            visited.push_back(std::string(callKey));
            executeSpecialBody_TraceOnlyChained(target->body, wid, *index,
                                                 1, visited, callKey, varStore);
            visited.pop_back();
            continue;
        }

        // When DISPATCH_VAR=1, intercept Var.Set / Var.Get before the UNKNOWN fallthrough.
        if (varGate) {
            if (std::strncmp(vpr, "Var.Set", 7) == 0 || std::strncmp(vpr, "Var.Get", 7) == 0) {
                char key[32], value[32];
                uint8_t scope = 0;
                bool ok = parseVarVerb(vpr, key, value, &scope);
                if (!ok) {
                    std::fprintf(stderr, "[BRAIN_DISPATCH_VAR_PARSE_FAIL] verb=%s wid=%d (malformed)\n", vp, wid);
                    std::fflush(stderr);
                    continue;
                }
                bool isSet = (std::strncmp(vpr, "Var.Set", 7) == 0);
                if (isSet)
                    handleVarSet(key, value, scope, varStore, wid);
                else
                    handleVarGet(key, scope, varStore, wid);
                continue;
            }
        }
        if (isRecognizedVerb(vpr)) {
            std::fprintf(stderr, "[BRAIN_DISPATCH] verb=%s wid=%d\n", vp, wid);
        } else if (isBridgeVerbToken(vpr)) {
            std::fprintf(stderr, "[BRAIN_DISPATCH] verb=%s wid=%d (bridge word: traced, not run)\n", vp, wid);
        } else {
            reportUnknownVerb(body, vi, vp);
        }
        std::fflush(stderr);
    }
}

// ---------------------------------------------------------------------------
// aliasToCanonical — DISPATCH-EFFECT-UNITEJECT-1
// Maps legacy ABL-style verb aliases to canonical dispatch verb names.
//   "coreEject"  → "Unit.Eject"
//   "corePower"  → "Brain.CorePower" (future; mapped here for completeness)
// Returns the canonical form if the input is a known alias; otherwise returns input unchanged.
static const char* aliasToCanonical(mc2::czstring verb) {
    if (std::strcmp(verb, "coreEject") == 0)
        return "Unit.Eject";
    // BRAIN-ALIAS-COREVERBS-1: carver_v_enhanced emits Brain.CoreEject (657 uses) — a
    // no-arg eject. Map it to the canonical Unit.Eject so the EJECT handler fires.
    // (Brain.CoreAttack carries a WID arg, so it is aliased at the handler prefix-check
    // instead — see executeSpecialBody_Apply, since aliasToCanonical is exact-strcmp only.)
    if (std::strcmp(verb, "Brain.CoreEject") == 0)
        return "Unit.Eject";
    if (std::strcmp(verb, "corePower") == 0)
        return "Brain.CorePower";
    if (std::strcmp(verb, "coreGuard") == 0)
        return "OPORD.CoreGuard";
    if (std::strcmp(verb, "coreRetreat") == 0)
        return "Unit.Retreat";
    return verb;
}

// ---------------------------------------------------------------------------
// BRAINSPECIAL-ALIAS-1: data-driven alias registry.
//
// Spec (discussion #18): "stable canonical keys + author-friendly scoped shorthand
// (Tactic.Standard -> tactic.standard)". Engine adaptation:
//   1. Registry seeded with the 5 built-in aliases (same set aliasToCanonical hardcodes).
//   2. Authorable `Aliases { <alias> = "<canonical>" }` block in the specials file
//      (parsed by the raw scanner; registered unconditionally, resolved gate-ON only —
//      same parse-unconditional / resolve-gated model as the CALL-CHAIN index).
//   3. Case-insensitive shorthand: a token matching a registry canonical or a
//      kRecognizedVerbs catalog entry case-insensitively is rewritten to the
//      canonical spelling (spec's `tactic.standard` form).
// Resolution is FIRST-TOKEN rewrite: verb args pass through untouched.
// Gate OFF: resolveVerbAliasToken returns its input pointer unchanged (no-op).
//
// FORBIDDEN-CALL CONTRACT (registry + resolver): string ops + fprintf only.
// No warrior pointer, no order functions.
struct AliasEntry { char alias[64]; char canonical[96]; };
static constexpr int kAliasRegistryCap = 32;
static AliasEntry g_aliasRegistry[kAliasRegistryCap];
static int       g_aliasRegistryCount = 0;

// Add (or overwrite by alias name). Returns false when the cap is hit.
static bool aliasRegistryAdd(mc2::czstring alias, mc2::czstring canonical) {
    if (!alias || !canonical || alias[0] == '\0' || canonical[0] == '\0')
        return false;
    for (int i = 0; i < g_aliasRegistryCount; ++i) {
        if (ciEquals(g_aliasRegistry[i].alias, alias)) {
            std::strncpy(g_aliasRegistry[i].canonical, canonical, 95);
            g_aliasRegistry[i].canonical[95] = '\0';
            return true;
        }
    }
    if (g_aliasRegistryCount >= kAliasRegistryCap) {
        std::fprintf(stderr, "[BRAIN_ALIAS_REG] WARN: registry cap (%d) reached — alias %s dropped\n",
                     kAliasRegistryCap, alias);
        std::fflush(stderr);
        return false;
    }
    AliasEntry& e = g_aliasRegistry[g_aliasRegistryCount++];
    std::strncpy(e.alias, alias, 63);         e.alias[63] = '\0';
    std::strncpy(e.canonical, canonical, 95); e.canonical[95] = '\0';
    return true;
}

// Re-seed the registry with the built-in aliases (mirrors aliasToCanonical).
// Called at the start of each specials parse (mission-load / harness path).
static void aliasRegistrySeed() {
    g_aliasRegistryCount = 0;
    aliasRegistryAdd("coreEject",       "Unit.Eject");
    aliasRegistryAdd("Brain.CoreEject", "Unit.Eject");
    aliasRegistryAdd("corePower",       "Brain.CorePower");
    aliasRegistryAdd("coreGuard",       "OPORD.CoreGuard");
    aliasRegistryAdd("coreRetreat",     "Unit.Retreat");
}

// resolveVerbAliasToken — first-token alias/shorthand resolution.
// Gate OFF (default): returns `verb` unchanged — byte-identical no-op.
// Gate ON: if the first token matches (1) a registry alias, (2) a registry
// canonical (case-insensitive), or (3) a kRecognizedVerbs entry (case-insensitive),
// rewrite the token to the canonical spelling into `out` and return `out`.
// Returns `verb` unchanged when no rewrite is needed.
static const char* resolveVerbAliasToken(mc2::czstring verb, char out[256]) {
    if (!s_brainAliasGate()) return verb;
    const char* te = verb;
    while (*te && *te != ' ' && *te != '\t') ++te;
    size_t tl = static_cast<size_t>((te - verb));
    if (tl == 0 || tl >= 96) return verb;
    char tok[96];
    std::memcpy(tok, verb, tl);
    tok[tl] = '\0';
    const char* canonical = nullptr;
    for (int i = 0; i < g_aliasRegistryCount && !canonical; ++i)
        if (ciEquals(g_aliasRegistry[i].alias, tok)) canonical = g_aliasRegistry[i].canonical;
    for (int i = 0; i < g_aliasRegistryCount && !canonical; ++i)
        if (ciEquals(g_aliasRegistry[i].canonical, tok)) canonical = g_aliasRegistry[i].canonical;
    for (int i = 0; kRecognizedVerbs[i] != nullptr && !canonical; ++i)
        if (ciEquals(kRecognizedVerbs[i], tok)) canonical = kRecognizedVerbs[i];
    if (!canonical) return verb;
    if (std::strcmp(canonical, tok) == 0) return verb;  // already canonical spelling
    (*std::format_to_n(out, (256) - 1, "{}{}", mc2::fmt::safe(canonical), mc2::fmt::safe(te)).out = '\0');     // te keeps the arg tail (incl. space)
    return out;
}

// ---------------------------------------------------------------------------
// bodyHasPowerdown
// Returns true if the body contains the Brain.CorePower false verb token.
bool bodyHasPowerdown(const BrainSpecialBody& body) {
    for (const std::string& verb : body.verbs) {
        char abuf[256];  // BRAINSPECIAL-ALIAS-1: registry resolve (no-op gate-OFF)
        const char* v = resolveVerbAliasToken(verb.c_str(), abuf);
        if (std::strcmp(v, "Brain.CorePower false") == 0)
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// bodyHasUnitEject — DISPATCH-EFFECT-UNITEJECT-1
// Returns true if the body contains a Unit.Eject (or coreEject alias) verb token.
bool bodyHasUnitEject(const BrainSpecialBody& body) {
    for (const std::string& verb : body.verbs) {
        char abuf[256];  // BRAINSPECIAL-ALIAS-1: registry resolve (no-op gate-OFF)
        const char* canonical = aliasToCanonical(resolveVerbAliasToken(verb.c_str(), abuf));
        if (std::strcmp(canonical, "Unit.Eject") == 0)
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// bodyHasCoreGuard — DISPATCH-EFFECT-COREGUARD-1
// Returns true if the body contains an OPORD.CoreGuard (or coreGuard alias) verb token.
bool bodyHasCoreGuard(const BrainSpecialBody& body) {
    for (const std::string& verb : body.verbs) {
        char abuf[256];  // BRAINSPECIAL-ALIAS-1: registry resolve (no-op gate-OFF)
        const char* canonical = aliasToCanonical(resolveVerbAliasToken(verb.c_str(), abuf));
        if (std::strcmp(canonical, "OPORD.CoreGuard") == 0)
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// bodyHasCoreMoveTo — DISPATCH-EFFECT-COREMOVETO-1
// Returns true if the body contains an OPORD.CoreMoveTo verb token.
// Token-prefix match: first word of the stored verb string must equal "OPORD.CoreMoveTo".
bool bodyHasCoreMoveTo(const BrainSpecialBody& body) {
    for (const std::string& verb : body.verbs) {
        char abuf[256];  // BRAINSPECIAL-ALIAS-1: registry resolve (no-op gate-OFF)
        const char* v = resolveVerbAliasToken(verb.c_str(), abuf);
        size_t vn = std::strlen(v);
        if (std::strncmp(v, "OPORD.CoreMoveTo", 16) == 0
            && (vn == 16 || v[16] == ' '))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// bodyHasCoreAttack — DISPATCH-EFFECT-COREATTACK-1
// Returns true if the body contains an OPORD.CoreAttack verb token.
// Token-prefix match: first word of the stored verb string must equal "OPORD.CoreAttack".
bool bodyHasCoreAttack(const BrainSpecialBody& body) {
    for (const std::string& verb : body.verbs) {
        char abuf[256];  // BRAINSPECIAL-ALIAS-1: registry resolve (no-op gate-OFF)
        const char* v = resolveVerbAliasToken(verb.c_str(), abuf);
        size_t vn = std::strlen(v);
        // BRAIN-ALIAS-COREVERBS-1: Brain.CoreAttack (carver_v_enhanced) shares the
        // OPORD.CoreAttack effect/slot; match either spelling (both 16-char prefixes).
        if ((std::strncmp(v, "OPORD.CoreAttack", 16) == 0
             || std::strncmp(v, "Brain.CoreAttack", 16) == 0)
            && (vn == 16 || v[16] == ' ' || v[16] == '\t'))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// bodyHasUnitRetreat — DISPATCH-EFFECT-UNITRETREAT-1
// Returns true if the body contains a Unit.Retreat (or coreRetreat alias) verb token.
bool bodyHasUnitRetreat(const BrainSpecialBody& body) {
    for (const std::string& verb : body.verbs) {
        char abuf[256];  // BRAINSPECIAL-ALIAS-1: registry resolve (no-op gate-OFF)
        const char* canonical = aliasToCanonical(resolveVerbAliasToken(verb.c_str(), abuf));
        if (std::strcmp(canonical, "Unit.Retreat") == 0)
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// bodyHasCorePatrol — BRAIN-OPORD-COREPATROL-1
// Returns true if the body contains an OPORD.CorePatrol verb token.
// Token-prefix match: first word of the stored verb string must equal "OPORD.CorePatrol".
bool bodyHasCorePatrol(const BrainSpecialBody& body) {
    for (const std::string& verb : body.verbs) {
        char abuf[256];  // BRAINSPECIAL-ALIAS-1: registry resolve (no-op gate-OFF)
        const char* v = resolveVerbAliasToken(verb.c_str(), abuf);
        size_t vn = std::strlen(v);
        if (std::strncmp(v, "OPORD.CorePatrol", 16) == 0
            && (vn == 16 || v[16] == ' ' || v[16] == '\t'))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// bodyHasEffect — DISPATCH-EFFECT-UNITRETREAT-1 (extended from COREATTACK-1)
// Returns true if the body has ANY effect verb that claims the GENERAL slot
// (currently: POWERDOWN, EJECT, GUARD, MOVETO, ATTACK, or RETREAT).
bool bodyHasEffect(const BrainSpecialBody& body) {
    return bodyHasPowerdown(body) || bodyHasUnitEject(body) || bodyHasCoreGuard(body)
        || bodyHasCoreMoveTo(body) || bodyHasCoreAttack(body) || bodyHasUnitRetreat(body);
}

// ---------------------------------------------------------------------------
// THE READER. compileBrainBody turns the text of a body into BrainLines, once, at load.

// The name of a state in the text after Unit.SetState / InState / NotInState: what stands in the quotes, or all of it; 31
// characters are kept.
void brainStateName(const char* p, char (&out)[32]) {
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '"') ++p;
    size_t n = 0;
    while (*p && *p != '"' && n < 31) out[n++] = *p++;
    out[n] = '\0';
}

namespace {

bool flowNumber(const std::string& s, double& out) {
    if (ciEquals(s, "TRUE")) { out = 1; return true; }
    if (ciEquals(s, "FALSE")) { out = 0; return true; }
    if (s.empty() || s.find_first_not_of("0123456789+-.eE") != std::string::npos) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

struct BrainWord { std::string text; size_t begin = 0, end = 0; bool quoted = false; BrainCompare op = BrainCompare::Truth; };

// The comparison mark at p and its length, 0 for none.
size_t compareMark(const std::string& s, size_t p, BrainCompare& op) {
    const bool eq = p + 1 < s.size() && s[p + 1] == '=';
    switch (p < s.size() ? s[p] : '\0') {
    case '<': op = eq ? BrainCompare::Le : BrainCompare::Lt; return eq ? 2 : 1;
    case '>': op = eq ? BrainCompare::Ge : BrainCompare::Gt; return eq ? 2 : 1;
    case '=': if (eq) op = BrainCompare::Eq; return eq ? 2 : 0;
    case '!': if (eq) op = BrainCompare::Ne; return eq ? 2 : 0;
    default: return 0;
    }
}

struct BrainReader {
    using Words = std::vector<BrainWord>;
    using Kind = BrainOperand::Kind;
    std::vector<std::string> lets;   // every name that a LET of the body sets
    bool        selected = false;    // a Select line stands before this one
    std::string error;               // the first thing wrong with the line

    void fail(const std::string& why) { if (error.empty()) error = why; }

    // The words of s from p up to a comment. "..." and [...] keep their blanks. In a condition the first comparison mark is
    // a word of its own, with or without blanks around it (the = of scope= is none).
    Words words(const std::string& s, size_t p, bool condition) {
        Words out;
        const auto ends = [&](size_t at) {
            BrainCompare op;
            return at >= s.size() || s[at] == ' ' || s[at] == '\t' || s[at] == ';' || (condition && compareMark(s, at, op) > 0);
        };
        while (p < s.size() && s[p] != ';') {
            if (s[p] == ' ' || s[p] == '\t') { ++p; continue; }
            BrainWord w;
            w.begin = p;
            const size_t mark = condition ? compareMark(s, p, w.op) : 0;
            const size_t close = s[p] == '"' ? s.find('"', p + 1) : s[p] == '[' ? s.find(']', p + 1) : 0;
            if (mark > 0) {
                p += mark;
                condition = false;
            } else if (close != 0 && close != std::string::npos) {
                w.quoted = true;
                w.text = s.substr(p + 1, close - p - 1);
                p = close + 1;
                if (!ends(p)) fail("text stands directly behind a closing quote or bracket");
            } else {
                if (close == std::string::npos) fail("an unclosed quote or bracket");
                if (s.compare(p, 6, "scope=") == 0) p += 6;
                for (; !ends(p); ++p) {
                    if (p > w.begin && (s[p] == '"' || s[p] == '[')) {
                        if (s.compare(w.begin, p - w.begin, "Var") == 0) break;   // Var[x]
                        fail("a quote or bracket stands inside a word");
                    }
                    if (condition && s[p] == '=') fail("a condition compares with == (or != < <= > >=)");
                }
                w.text = s.substr(w.begin, p - w.begin);
            }
            w.end = p;
            out.push_back(std::move(w));
        }
        return out;
    }

    // An argument of a bridge command, in the spelling the bridge reads.
    std::vector<BrainOperand> arguments(const std::string& s, const Words& w, size_t from, size_t to) const {
        std::vector<BrainOperand> out;
        for (; from < to; ++from) {
            BrainOperand& o = out.emplace_back();
            double n = 0;
            o.text = s.substr(w[from].begin, w[from].end - w[from].begin);
            if (w[from].quoted || flowNumber(o.text, n)) continue;
            o.kind = o.text == "self" ? Kind::Self : isLet(o.text) ? Kind::LetVar : Kind::Word;
        }
        return out;
    }
    bool isLet(const std::string& name) const { return std::find(lets.begin(), lets.end(), name) != lets.end(); }

    // The value that the words from..to spell.
    BrainOperand operand(const std::string& s, const Words& w, size_t from, size_t to) {
        BrainOperand o;
        const BrainWord& first = w[from];
        const size_t count = to - from;
        double n = 0;
        o.text = first.text;
        if (count > 1) o.text = s.substr(first.begin, w[to - 1].end - first.begin);
        if (first.quoted) return o;
        if (first.text == "Var") {
            const std::string scope = count == 3 ? w[from + 2].text : "scope=Unit";
            if (count < 2 || count > 3 || (scope != "scope=Mission" && scope != "scope=Unit")) { fail("Var needs one name, and scope=Mission or nothing behind it"); return o; }
            o.kind = Kind::Var;
            o.mission = scope == "scope=Mission";
            o.text = w[from + 1].text;
        } else if (first.text == "Position.New" || first.text == "Math.Random") {
            const bool position = first.text == "Position.New";
            o.kind = position ? Kind::PositionNew : Kind::MathRandom;
            if (count != (position ? 4u : 3u)) { fail(first.text + " has the wrong number of values"); return o; }
            for (size_t i = from + 1; i < to; ++i) {
                o.args.push_back(operand(s, w, i, i + 1));
                if (o.args.back().kind == Kind::Text && !flowNumber(o.args.back().text, n)) fail(first.text + " needs numbers");
            }
        } else if (count == 1 && first.text == "self") {
            o.kind = Kind::Self;
        } else if (count == 1 && isLet(first.text)) {
            o.kind = Kind::LetVar;
        } else if (const techscript::BridgeRow* row = flowNumber(first.text, n) ? nullptr : techscript::bridgeFind(first.text.c_str())) {
            if ((row->cls == techscript::BridgeClass::Read || row->cls == techscript::BridgeClass::ReadSelf) && row->returns) {
                o.kind = Kind::Read;
                o.text = first.text;
                o.args = arguments(s, w, from + 1, to);
                o.afterSelect = selected;
            } else if (first.text.find('.') != std::string::npos) {   // a bare word such as guard is text
                fail(first.text + " is not a read: it cannot stand where a value stands");
            }
        }
        return o;
    }

    // `<value> <op> <value>`, `NOT <condition>`, `Unit.InState "x"`, or a bare value.
    BrainCondition condition(const std::string& s, size_t p) {
        BrainCondition c;
        const Words w = words(s, p, true);
        size_t from = 0, mark = 0;
        for (; from < w.size() && !w[from].quoted && w[from].text == "NOT"; ++from) c.negate = !c.negate;
        if (from == w.size()) { fail("a condition needs a value"); return c; }
        char buf[256];
        const std::string first = w[from].quoted ? "" : resolveVerbAliasToken(w[from].text.c_str(), buf);
        if (first == "Unit.InState" || first == "Unit.NotInState") {
            c.state = true;
            c.notIn = first == "Unit.NotInState";
            if (w.size() != from + 2 || w[from + 1].op != BrainCompare::Truth) { fail(first + " needs the name of one state"); return c; }
            brainStateName(s.substr(w[from + 1].begin, w[from + 1].end - w[from + 1].begin).c_str(), c.stateName);
            return c;
        }
        for (mark = from; mark < w.size() && w[mark].op == BrainCompare::Truth; ++mark) {}
        if (mark == w.size()) { c.a = operand(s, w, from, mark); return c; }
        c.op = w[mark].op;
        size_t to = w.size();
        if (mark == from || mark + 1 == to) { fail("a condition needs a value on each side of its comparison"); return c; }
        for (size_t i = mark + 1; i < to; ++i) {
            BrainCompare op;
            for (size_t k = 0; !w[i].quoted && k < w[i].text.size(); ++k)
                if (compareMark(w[i].text, k, op) > 0) fail("a condition holds one comparison");
        }
        // the older spelling `Var [x] == 1 scope=Mission`: the scope belongs to the Var on the left
        const auto isVar = [&](size_t i) { return !w[i].quoted && w[i].text == "Var"; };
        const bool lateScope = mark == from + 2 && isVar(from) && !isVar(mark + 1) && to > mark + 2 && w[to - 1].text.compare(0, 6, "scope=") == 0;
        c.a = operand(s, w, from, mark);
        if (lateScope) c.a.mission = w[--to].text == "scope=Mission";
        c.b = operand(s, w, mark + 1, to);
        return c;
    }
};

}  // namespace

// Reads every line of the body and matches its IF blocks. False, with a message: a line cannot be read, and the body is
// left without lines, in a lenient file as well. To be called when every Aliases block that counts for the body is known.
static bool compileBrainBody(BrainSpecialBody& body, std::string_view special) {
    constexpr size_t kMaxIfDepth = 8;
    constexpr const char* kBlanks = " \t";
    const bool strict = !body.where.empty() && techScriptFileIsStrict(body.where.front().file);
    auto lines = std::make_shared<std::vector<BrainLine>>(body.verbs.size());
    std::vector<size_t> rest(body.verbs.size());   // where the text after the first word of each line starts
    BrainReader read;
    size_t at = 0;
    body.flowBody = false;
    body.called.clear();

    // First what each line is: a LET names its variable for the whole body.
    for (; at < lines->size() && read.error.empty(); ++at) {
        BrainLine& l = (*lines)[at];
        const std::string& verb = body.verbs[at];
        const size_t cut = std::min(verb.find_first_of(" \t;"), verb.size());
        char buf[256];
        l.name = resolveVerbAliasToken(verb.substr(0, cut).c_str(), buf) + verb.substr(cut);
        const std::string& s = l.name;
        // A body that calls others runs again at every step: the called body gives its orders through the caller's marks.
        if (char callee[128]; parseCallVerbKey(s.c_str(), callee)) { body.called.emplace_back(callee); body.flowBody = true; }
        size_t& p = rest[at];
        p = std::min(s.find_first_of(" \t;"), s.size());
        const std::string word = s.substr(0, p);
        static constexpr struct { const char* word; BrainLineKind kind; } kControl[] = {
            {"IF", BrainLineKind::If}, {"ELSEIF", BrainLineKind::ElseIf}, {"ELSE", BrainLineKind::Else}, {"ENDIF", BrainLineKind::EndIf},
            {"LET", BrainLineKind::Let}, {"WAIT", BrainLineKind::Wait}, {"WAIT_UNTIL", BrainLineKind::WaitUntil},
            {"Unit.InState", BrainLineKind::State}, {"Unit.NotInState", BrainLineKind::State}};
        for (const auto& c : kControl) if (word == c.word) l.kind = c.kind;
        if (s == "STOP") l.kind = BrainLineKind::Stop;
        body.flowBody = body.flowBody || l.kind != BrainLineKind::Order;
        const size_t next = std::min(s.find_first_not_of(kBlanks, p), s.size());
        if (l.kind == BrainLineKind::Else && s.compare(next, 2, "IF") == 0 && (next + 2 == s.size() || std::strchr(" \t;", s[next + 2]))) {
            l.kind = BrainLineKind::ElseIf;
            p = next + 2;
        } else if (l.kind == BrainLineKind::Else || l.kind == BrainLineKind::EndIf) {
            if (next < s.size() && s[next] != ';') read.fail(word + " takes nothing after it");
        } else if (l.kind == BrainLineKind::Let) {
            const size_t end = std::min(s.find_first_of(" \t=;\"[", next), s.size());
            const size_t eq = s.find_first_not_of(kBlanks, end);
            double n = 0;
            l.let = s.substr(next, end - next);
            if (l.let.empty() || l.let == "self" || flowNumber(l.let, n) || eq == std::string::npos || s[eq] != '=' || s.compare(eq, 2, "==") == 0) read.fail("LET needs a name, '=' and a value");
            else if (l.let.compare(0, 2, "__") == 0) read.fail("LET: names that start with __ belong to the engine");
            else if (l.let.size() > 31) read.fail("LET: a name longer than 31 characters is not kept");
            else p = eq + 1;
            read.lets.push_back(l.let);
        }
        if (!read.error.empty()) break;
    }

    struct Block { std::vector<size_t> heads; bool seenElse = false; };
    std::vector<Block> open;
    for (at = read.error.empty() ? 0 : at; at < lines->size() && read.error.empty(); ++at) {
        BrainLine& l = (*lines)[at];
        const std::string& s = l.name;
        const BrainLineKind kind = l.kind;
        const size_t p = rest[at];
        if (kind == BrainLineKind::Order) {
            if (const techscript::BridgeRow* row = techscript::bridgeFind(s.c_str())) {
                BrainReader lenient = read;   // the bridge itself says what is wrong with an argument, when the line runs
                const BrainReader::Words w = lenient.words(s, p, false);
                l.bridge = true;
                l.args = read.arguments(s, w, 0, w.size());
                read.selected = read.selected || std::strncmp(row->name, "select", 6) == 0;
            }
        } else if (kind == BrainLineKind::State) {
            if (!open.empty()) read.fail("a Unit.InState / Unit.NotInState line cannot stand inside an IF block");
            l.cond.state = true;
            l.cond.notIn = s.compare(0, 15, "Unit.NotInState") == 0;
            brainStateName(s.c_str() + p, l.cond.stateName);
        } else if (kind == BrainLineKind::Wait) {
            char* end = nullptr;
            l.seconds = std::strtof(s.c_str() + p, &end);
            l.malformed = end == s.c_str() + p || !std::isfinite(l.seconds) || l.seconds < 0.0f;
            if (l.malformed && strict) read.fail("WAIT needs a number of seconds");
        } else if (kind == BrainLineKind::Let) {
            const BrainReader::Words w = read.words(s, p, false);
            if (w.empty()) read.fail("LET needs a name, '=' and a value");
            else l.cond.a = read.operand(s, w, 0, w.size());
        } else if (kind == BrainLineKind::If || kind == BrainLineKind::ElseIf || kind == BrainLineKind::WaitUntil) {
            const size_t next = s.find_first_not_of(kBlanks, p);
            if (next == std::string::npos || s[next] == ';') read.fail((kind == BrainLineKind::If ? "IF" : kind == BrainLineKind::ElseIf ? "ELSE IF" : "WAIT_UNTIL") + std::string(" needs a condition"));
            else l.cond = read.condition(s, p);
            if (kind == BrainLineKind::WaitUntil && !strict && !read.error.empty()) {   // never opens, as before
                l.malformed = true;
                if (at < body.where.size()) techScriptMessage(body.where[at].file, body.where[at].line, read.error + "; this WAIT_UNTIL stays closed", special);
                read.error.clear();
            }
        }
        if (!read.error.empty()) break;
        if (kind == BrainLineKind::If) {
            if (open.size() >= kMaxIfDepth) { read.fail("IF is nested deeper than " + std::to_string(kMaxIfDepth) + " levels"); break; }
            open.push_back({{at}, false});
        } else if (kind == BrainLineKind::ElseIf || kind == BrainLineKind::Else || kind == BrainLineKind::EndIf) {
            if (open.empty()) { read.fail(s.substr(0, s.find_first_of(" \t;")) + " without an IF"); break; }
            Block& block = open.back();
            if (block.seenElse && kind != BrainLineKind::EndIf) { read.fail("ELSE IF or ELSE after an ELSE of the same IF"); break; }
            (*lines)[block.heads.back()].next = static_cast<int16_t>(at);
            if (kind == BrainLineKind::EndIf) {
                for (const size_t head : block.heads) (*lines)[head].end = static_cast<int16_t>(at);
                open.pop_back();
            } else {
                block.heads.push_back(at);
                block.seenElse = kind == BrainLineKind::Else;
            }
        }
    }
    if (read.error.empty() && !open.empty()) {
        at = open.back().heads.front();
        read.fail("IF without an ENDIF");
    }
    if (read.error.empty()) {
        body.lines = std::move(lines);
        return true;
    }
    const BrainSpecialLine where = at < body.where.size() ? body.where[at] : BrainSpecialLine{"specials", 0};
    techScriptMessage(where.file, where.line, read.error + "; the Special does not run", special);
    body = {};
    return false;
}

// Compiles the Specials of one file. A Body that is refused refuses its whole Special, the Bodies before it as well.
static void compileSpecials(SpecialIndex& index) {
    for (size_t from = 0, to = 0; from < index.size(); from = to) {
        bool refused = index[from].refused;
        for (; to < index.size() && index[to].special == index[from].special; ++to)
            refused = refused || !compileBrainBody(index[to].body, index[to].key);
        for (size_t i = from; refused && i < to; ++i) {
            index[i].refused = true;
            index[i].body = {};
        }
    }
}

// ---------------------------------------------------------------------------
// BRAINSPECIAL-FLOW-WAIT-1 helpers.
//
// FORBIDDEN-CALL CONTRACT (all four helpers): string ops + runtime-field writes +
// fprintf only. NO order functions, NO warrior mutation beyond MechBrainRuntime
// wait/flow bookkeeping fields.

// brainFlowActiveForBody — warrior.cpp's per-tick decision helper: flow gating applies
// to this body (gate ON + body carries flow verbs). Callers switch to every-tick
// re-dispatch and skip the class-level once-guard pre-set when this returns true.
bool brainFlowActiveForBody(const BrainSpecialBody& body) {
    return s_brainFlowGate() && body.flowBody;
}

// True if vpCanon is one of the GENERAL-slot effect verbs (the once-per-mission orders).
// Used for the per-verb-index refire guard while flow gating is active.
// CorePatrol records a successful once-mode start separately.
static bool isGeneralEffectVerbToken(mc2::czstring v) {
    if (std::strcmp(v, "Brain.CorePower false") == 0) return true;
    if (std::strcmp(v, "Unit.Eject") == 0)            return true;
    if (std::strcmp(v, "OPORD.CoreGuard") == 0)       return true;
    if (std::strcmp(v, "Unit.Retreat") == 0)          return true;
    if ((std::strncmp(v, "OPORD.CoreMoveTo", 16) == 0
         || std::strncmp(v, "OPORD.CoreAttack", 16) == 0
         || std::strncmp(v, "Brain.CoreAttack", 16) == 0)
        && (v[16] == ' ' || v[16] == '\t' || v[16] == '\0'))
        return true;
    return false;
}

// Find (or create) the wait-state slot for a verb index. Returns nullptr on cap
// overflow (soft-fail: caller traces and does NOT gate — the WAIT is skipped so a
// runaway fixture cannot wedge the body forever).
static BrainWaitState* flowFindOrCreateWaitState(MechBrainRuntime* rt, uint16_t verbIdx) {
    for (int i = 0; i < rt->waitStateCount; ++i)
        if (rt->waitStates[i].verbIndex == verbIdx)
            return &rt->waitStates[i];
    if (rt->waitStateCount >= MechBrainRuntime::kBrainWaitCap)
        return nullptr;
    BrainWaitState& ws = rt->waitStates[rt->waitStateCount++];
    ws.verbIndex  = verbIdx;
    ws.armed      = 0;
    ws.satisfied  = 0;
    ws.deadlineMs = 0;
    return &ws;
}

// Per-verb-index effect refire guard (flow-active bodies re-dispatch every tick).
static bool flowVerbFired(const MechBrainRuntime* rt, uint16_t verbIdx) {
    for (int i = 0; i < rt->flowFiredCount; ++i)
        if (rt->flowFiredIdx[i] == verbIdx)
            return true;
    return false;
}

// False when the marks are full (the caller says so in a TS04 message).
static bool flowMarkFired(MechBrainRuntime* rt, uint16_t verbIdx) {
    if (flowVerbFired(rt, verbIdx)) return true;
    if (rt->flowFiredCount >= MechBrainRuntime::kBrainFlowFiredCap) {
        std::fprintf(stderr, "[BRAIN_FLOW_FIRED_OVERFLOW] idx=%u cap=%d\n",
                     static_cast<unsigned>(verbIdx), MechBrainRuntime::kBrainFlowFiredCap);
        std::fflush(stderr);
        return false;
    }
    rt->flowFiredIdx[rt->flowFiredCount++] = verbIdx;
    return true;
}

// ---------------------------------------------------------------------------
// BRAIN-DECISION-INTENT-QUEUE-1: MC2_BRAIN_INTENT_QUEUE gate + emit helper.
//
// When gate ON, the 6 verb handlers in executeSpecialBody_Apply push a BrainOrderIntent
// to runtime->pendingIntents[] INSTEAD of calling warrior->setGeneralTacOrder directly.
// commitBrainIntents() (below) is the ONLY function that calls setGeneralTacOrder when
// gate ON.
//
// Gate OFF (default): each verb calls setGeneralTacOrder directly — byte-identical to
// the pre-BRAIN-DECISION-INTENT-QUEUE-1 behavior.

static bool s_intentQueueEnabled() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// ---------------------------------------------------------------------------
// BRAIN-WORLD-SNAPSHOT-1: MC2_BRAIN_SNAPSHOT gate (default OFF).
//
// Gate OFF (default): once-guards in warrior.cpp read live runtime->*EffectApplied
//   directly — byte-identical to pre-snapshot behavior.
// Gate ON: once-guards read snapshot.effectApplied[N] populated by
//   buildBrainWorldSnapshot() called right before the once-guard block.
//   The live runtime writes (*EffectApplied = 1) are NOT moved this rung.
//
// IDs-not-pointers: snapshot stores WatchIDs, not pointers. ATTACK target
//   team + existence still read live via ObjectManager::getByWatchID (deferred
//   to rung 7/8 when a target/contact table snapshot is added).
bool s_brainSnapshotEnabled() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// buildBrainWorldSnapshot — defined in warrior.cpp (static helper; needs protected access).

// Pushes one BrainOrderIntent onto runtime->pendingIntents[].
// Returns true if pushed, false if buffer full (soft-fail; rare — cap is 4).
// Caller must check gate before calling.
bool emitBrainIntent(MechBrainRuntime* runtime, int warriorId,
                     TacticalOrderCode orderType, int targetWID,
                     float wx, float wy, float wz,
                     uint32_t sourceBodyId) {
    if (!runtime) return false;
    if (runtime->pendingIntentCount >= kBrainIntentCap) {
        std::fprintf(stderr, "[BRAIN_INTENT_EMIT_OVERFLOW] wid=%d order=%d cap=%d\n",
                     warriorId, static_cast<int>(orderType), kBrainIntentCap);
        std::fflush(stderr);
        return false;
    }
    BrainOrderIntent& out = runtime->pendingIntents[runtime->pendingIntentCount++];
    out.warriorId   = warriorId;
    out.slot        = BrainIntentSlot::GENERAL;
    out.kind        = BrainIntentKind::ORDER;   // pendingIntents slots are reused — set kind explicitly
    out.orderType   = orderType;
    out.targetWID   = targetWID;
    out.waypoint[0] = wx;
    out.waypoint[1] = wy;
    out.waypoint[2] = wz;
    out.sourceBodyId = sourceBodyId;
    out.brainTick   = getBrainTickIndex();
    return true;
}

// DISPATCH-INTENT-CLEARMOVEORDERS-1: emit a CLEAR_MOVE intent (movement-queue scrub).
// Intent-only — the actual warrior->clearMoveOrders() runs in commitBrainIntents (the sole
// contract-permitted mutator). Mirrors emitBrainIntent's overflow + tick-stamp handling.
bool emitBrainClearMoveIntent(MechBrainRuntime* runtime, int warriorId) {
    if (!runtime) return false;
    if (runtime->pendingIntentCount >= kBrainIntentCap) {
        std::fprintf(stderr, "[BRAIN_INTENT_EMIT_OVERFLOW] wid=%d order=CLEAR_MOVE cap=%d\n",
                     warriorId, kBrainIntentCap);
        std::fflush(stderr);
        return false;
    }
    BrainOrderIntent& out = runtime->pendingIntents[runtime->pendingIntentCount++];
    out.warriorId   = warriorId;
    out.slot        = BrainIntentSlot::GENERAL;
    out.kind        = BrainIntentKind::CLEAR_MOVE;
    out.orderType   = TACTICAL_ORDER_NONE;   // unused for CLEAR_MOVE
    out.targetWID   = -1;
    out.waypoint[0] = 0.0f;
    out.waypoint[1] = 0.0f;
    out.waypoint[2] = 0.0f;
    out.sourceBodyId = 0;
    out.brainTick   = getBrainTickIndex();
    return true;
}

// UNITQUERY-SETTARGETPRIORITY-1: emit a TARGET_POLICY intent (per-warrior target-priority
// list write). Applied via MechWarrior::setTargetPriority() in commitBrainIntents (the sole
// permitted mutator). policyArgs = {slot,type,param1,param2,param3} (already symbol-resolved).
bool emitBrainTargetPolicyIntent(MechBrainRuntime* runtime, int warriorId,
                                 long slot, long type, long p1, long p2, long p3) {
    if (!runtime) return false;
    if (slot < 0 || slot >= kBrainTargetPrioritySlots) {   // HUNT-022-01: slot outside the warrior list
        return false;
    }
    if (runtime->pendingIntentCount >= kBrainIntentCap) {
        std::fprintf(stderr, "[BRAIN_INTENT_EMIT_OVERFLOW] wid=%d order=TARGET_POLICY cap=%d\n",
                     warriorId, kBrainIntentCap);
        std::fflush(stderr);
        return false;
    }
    BrainOrderIntent& out = runtime->pendingIntents[runtime->pendingIntentCount++];
    out.warriorId   = warriorId;
    out.slot        = BrainIntentSlot::GENERAL;
    out.kind        = BrainIntentKind::TARGET_POLICY;
    out.orderType   = TACTICAL_ORDER_NONE;
    out.targetWID   = -1;
    out.waypoint[0] = 0.0f; out.waypoint[1] = 0.0f; out.waypoint[2] = 0.0f;
    out.sourceBodyId = 0;
    out.brainTick   = getBrainTickIndex();
    out.policyArgs[0] = static_cast<int32_t>(slot);
    out.policyArgs[1] = static_cast<int32_t>(type);
    out.policyArgs[2] = static_cast<int32_t>(p1);
    out.policyArgs[3] = static_cast<int32_t>(p2);
    out.policyArgs[4] = static_cast<int32_t>(p3);
    return true;
}

// TechScript bridge (order 1986): a SELF call is stored and made by commitBrainIntents, in the unit's intent order.
bool emitBrainBridgeIntent(MechBrainRuntime* runtime, int warriorId, const techscript::BridgeCall& call) {
    if (!runtime) return false;
    if (runtime->pendingIntentCount >= kBrainIntentCap) {
        std::fprintf(stderr, "[BRAIN_INTENT_EMIT_OVERFLOW] wid=%d order=BRIDGE cap=%d\n", warriorId, kBrainIntentCap);
        std::fflush(stderr);
        return false;
    }
    BrainOrderIntent& out = runtime->pendingIntents[runtime->pendingIntentCount++];
    out.warriorId   = warriorId;
    out.slot        = BrainIntentSlot::GENERAL;
    out.kind        = BrainIntentKind::BRIDGE;
    out.orderType   = TACTICAL_ORDER_NONE;
    out.targetWID   = -1;
    out.waypoint[0] = 0.0f; out.waypoint[1] = 0.0f; out.waypoint[2] = 0.0f;
    out.sourceBodyId = 0;
    out.brainTick   = getBrainTickIndex();
    out.bridge      = call;
    return true;
}

// Once-only state of the bridge DO lines: one unit variable "__bridge.<n>" per 32 lines holds the bits as a whole
// number. The var store is saved with the unit (BRN1), so a loaded game does not run an accepted line again.
constexpr unsigned kBridgeLineCap = 256;
// Marks of a called Special: idx is (calleeIndex + 1) * 256 + line, kept under "__bridge.<calleeIndex>.<line / 32>"; the marks of the
// root body (idx < 256) keep their own key "__bridge.<line / 32>". 256 is a multiple of 32, so the bit is idx % 32 in both.
static void bridgeLineKey(unsigned idx, char (&key)[32]) {
    if (idx < kBridgeLineCap) std::snprintf(key, sizeof(key), "%s%u", kBridgeMarkerPrefix, idx / 32);
    else std::snprintf(key, sizeof(key), "%s%u.%u", kBridgeMarkerPrefix, idx / kBridgeLineCap - 1, (idx % kBridgeLineCap) / 32);
}
static uint32_t bridgeLineWord(const VarStore& vs, unsigned idx) {
    char key[32];
    bridgeLineKey(idx, key);
    const VarEntry* e = vs.find(key, VarScope::Unit);
    return e ? static_cast<uint32_t>(std::strtoul(e->value, nullptr, 10)) : 0u;
}
bool bridgeLineFired(const VarStore& vs, unsigned idx) {
    return idx <= 0xFFFFu && ((bridgeLineWord(vs, idx) >> (idx % 32)) & 1u) != 0;
}
bool bridgeLineCanRecord(const VarStore& vs, unsigned idx) {
    char key[32];
    bridgeLineKey(idx, key);
    return idx <= 0xFFFFu && (vs.find(key, VarScope::Unit) || vs.count < VarStore::kVarStoreCap);
}
void bridgeLineMarkFired(VarStore& vs, unsigned idx) {
    if (idx > 0xFFFFu) return;
    char key[32], value[16];
    bridgeLineKey(idx, key);
    std::snprintf(value, sizeof(value), "%u", bridgeLineWord(vs, idx) | (1u << (idx % 32)));
    vs.set(key, value, VarScope::Unit);
}

// One DO line that no engine word owns: the bridge. Prints what it did or why it refused; returns false for an
// unknown word (the caller keeps its [BRAIN_DISPATCH_UNKNOWN] line).
static bool dispatchBridgeVerb(const char* line, MechWarrior* warrior, int wid, MechBrainRuntime* runtime,
                               const VarStore* vars, mc2::czstring special, const BrainSpecialBody& body, size_t vi,
                               bool* dropped = nullptr) {
    char word[96];
    size_t wl = 0;
    while (line[wl] && line[wl] != ' ' && line[wl] != '\t' && wl < sizeof(word) - 1) { word[wl] = line[wl]; ++wl; }
    word[wl] = '\0';
    if (!techscript::bridgeFind(word)) return false;   // not ours: the caller prints the unknown-word line
    techscript::BridgeCaller who;
    who.unit = warrior;
    who.missionRunner = warrior == nullptr;   // only the mission runner runs a Special without a unit
    who.vars = vars;
    if (runtime) {
        for (int k = 0; k < runtime->pendingIntentCount; ++k)
            if (runtime->pendingIntents[k].kind == BrainIntentKind::BRIDGE) { who.afterQueued = true; break; }
    }
    techscript::BridgeCall call;
    std::string why;
    const auto outcome = techscript::bridgePrepare(line, who, call, why);
    // File and line of the script line (TS04), the way every other TechScript message names it.
    auto say = [&](const std::string& reason) {
        const std::string_view key = special ? special : "";
        if (vi < body.where.size()) techScriptMessage(body.where[vi].file, body.where[vi].line, reason, key);
        else techScriptMessage("specials", 0, reason, key);
    };
    if (outcome == techscript::Outcome::Refused) {
        say(why);
    } else if (outcome == techscript::Outcome::Queue) {
        if (!emitBrainBridgeIntent(runtime, wid, call)) {
            say("not stored: the unit has no intent queue (TechBrain policy) or it is full");
            if (dropped && runtime) *dropped = true;   // without a queue at all the line is not given again and again
        }
    } else {
        techscript::bridgeRun(call, warrior);
    }
    return true;
}

// ---------------------------------------------------------------------------
// executeSpecialBody_Apply
//
// 1B EFFECT DISPATCHER — gate MC2_BRAIN_DISPATCH_APPLY=1 (requires MC2_BRAIN_DISPATCH=1).
//
// RELAXED-CALL GUARD CONTRACT:
//   Permitted verbs (SIX total): Brain.CorePower false → POWERDOWN,
//   Unit.Eject (or coreEject alias) → EJECT, OPORD.CoreGuard (or coreGuard alias) → GUARD,
//   OPORD.CoreMoveTo x y z → MOVETO_POINT, OPORD.CoreAttack <wid> → ATTACK_OBJECT,
//   Unit.Retreat (or coreRetreat alias) → WITHDRAW.
//   All other verbs produce [BRAIN_DISPATCH] or [BRAIN_DISPATCH_UNKNOWN] trace only.
//   FORBIDDEN in this function: orderAttackObject, setAttackTarget, setSituationOpenFire,
//   setPlayerTacOrder, setAlarmTacOrder, requestHelp,
//   requestTarget, calcTacOrder, coreMoveTo, setMainGoal, clearCurTacOrder,
//   any movement/attack/OPORD-advance/commander function NOT listed above.
//   BRAIN-DECISION-INTENT-QUEUE-1 (gate MC2_BRAIN_INTENT_QUEUE):
//   When gate ON:  the 6 verb handlers call emitBrainIntent() — NO setGeneralTacOrder here.
//                  commitBrainIntents() (below) is the sole caller of setGeneralTacOrder.
//   When gate OFF: the 6 verb handlers call warrior->setGeneralTacOrder() directly (unchanged).
//   Verified by inspection: exactly six effect-verb branches (gate OFF callsites = 6;
//   gate ON emitBrainIntent() calls = 6 in commitBrainIntents).
//
// Returns true if a GENERAL-slot effect (POWERDOWN, EJECT, GUARD, MOVETO, ATTACK, or RETREAT) was applied.
// Caller uses the return value to suppress the synthetic HOLD_TASK (one GENERAL-slot write per tick).
//
// executeSpecialBody_TraceOnly traces chained bodies and gives no orders; executeSpecialBody_Apply
// runs them.
// ---------------------------------------------------------------------------
// Values, conditions and LET. One evaluator for IF, ELSE IF and WAIT_UNTIL.
namespace {

constexpr int kBridgeCallsPerStep = 64;

struct FlowEval {
    MechWarrior*             warrior = nullptr;
    VarStore*                vars = nullptr;
    mc2::czstring            special = nullptr;
    const BrainSpecialBody*  body = nullptr;
    size_t                   vi = 0;
    int*                     calls = nullptr;   // bridge calls of this unit in this step
    bool                     failed = false;    // a value could not be worked out; the message was said
    bool                     deferred = false;  // a read waits for an earlier queued line of this body: the body stops for this step
};

// A message about the line that is being run, once per line and reason (not once per step).
void flowReport(FlowEval& e, const std::string& reason) {
    e.failed = true;
    const bool have = e.body && e.vi < e.body->where.size();
    const std::string file = have ? e.body->where[e.vi].file : std::string("specials");
    const int line = have ? e.body->where[e.vi].line : 0;
    const std::string key = file + ":" + std::to_string(line) + ":" + reason;
    std::vector<std::string>& seen = techScriptUnknownSeen();
    for (const std::string& s : seen)
        if (s == key) return;
    seen.push_back(key);
    techScriptMessage(file, line, reason, e.special ? e.special : "");
}

std::string flowNumberText(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.9g", v);
    return buf;
}

// The unit's own object id (what `getid` gives in its own selection).
std::string flowSelf(FlowEval& e) {
    techscript::BridgeCaller who;
    who.unit = e.warrior;
    who.vars = e.vars;
    techscript::BridgeCall call;
    std::string why;
    if (e.calls && ++*e.calls > kBridgeCallsPerStep) { flowReport(e, "more than 64 bridge calls in one step; the body stops"); return {}; }
    if (!e.warrior || techscript::bridgePrepare("getid", who, call, why) != techscript::Outcome::RunNow) {
        flowReport(e, "self: this Special has no unit");
        return {};
    }
    return std::to_string(techscript::bridgeRun(call, e.warrior).integer);
}

std::string flowValue(FlowEval& e, const BrainOperand& o);

// A bridge command with the values of its arguments.
std::string flowCommand(FlowEval& e, const std::string& word, const std::vector<BrainOperand>& args) {
    std::string out = word.substr(0, word.find_first_of(" \t;"));
    for (const BrainOperand& arg : args) out += " " + flowValue(e, arg);
    return out;
}

// A READ / READ-SELF bridge call as a value.
std::string flowBridgeValue(FlowEval& e, const BrainOperand& o) {
    if (e.calls && ++*e.calls > kBridgeCallsPerStep) { flowReport(e, "more than 64 bridge calls in one step; the body stops"); return {}; }
    const std::string line = flowCommand(e, o.text, o.args);
    if (e.failed) return {};
    // the selection of a Select line ends with the commit, so the read would see the unit alone
    if (o.afterSelect) { flowReport(e, "a read cannot follow a Select line of the same body: its selection ends with the commit"); return {}; }
    techscript::BridgeCaller who;
    who.unit = e.warrior;
    who.vars = e.vars;
    if (const MechBrainRuntime* rt = e.warrior ? e.warrior->getBrainRuntime() : nullptr) {   // as DO lines: a read sees the earlier queued lines
        for (int k = 0; k < rt->pendingIntentCount; ++k)
            if (rt->pendingIntents[k].kind == BrainIntentKind::BRIDGE) { who.afterQueued = true; break; }
    }
    techscript::BridgeCall call;
    std::string why;
    const auto outcome = techscript::bridgePrepare(line.c_str(), who, call, why);
    if (outcome == techscript::Outcome::Queue) { e.failed = e.deferred = true; return {}; }   // the next step reads the committed value
    if (outcome != techscript::Outcome::RunNow) { flowReport(e, outcome == techscript::Outcome::Refused ? why : o.text + " is not a read"); return {}; }
    const techscript::BridgeResult r = techscript::bridgeRun(call, e.warrior);
    return r.type == 'r' ? flowNumberText(r.real) : std::to_string(r.integer);   // 'b' is 0 or 1
}

const char* flowVariable(FlowEval& e, const BrainOperand& o) {
    if (o.mission) return s_missionVarGate() ? g_missionVarStore.get(o.text.c_str()) : "0";
    return e.vars ? e.vars->get(o.text.c_str(), VarScope::Unit) : "0";
}

std::string flowValue(FlowEval& e, const BrainOperand& o) {
    using Kind = BrainOperand::Kind;
    switch (o.kind) {
    case Kind::Text: return o.text;
    case Kind::Word:
    case Kind::LetVar:
        if (e.vars)
            if (const VarEntry* v = static_cast<const VarStore*>(e.vars)->find(o.text.c_str(), VarScope::Unit)) return v->value;
        return o.kind == Kind::Word ? o.text : "0";
    case Kind::Self: return flowSelf(e);
    case Kind::Var: return flowVariable(e, o);
    case Kind::Read: return flowBridgeValue(e, o);
    case Kind::PositionNew: {
        std::string out;
        for (const BrainOperand& arg : o.args) {
            double n = 0;
            if (!flowNumber(flowValue(e, arg), n)) { flowReport(e, "Position.New needs three numbers"); return {}; }
            out += (out.empty() ? "" : " ") + flowNumberText(n);
        }
        if (out.size() > 31) { flowReport(e, "Position.New: the three numbers are longer than a variable holds (31 characters)"); return {}; }
        return out;
    }
    case Kind::MathRandom: {
        double lo = 0, hi = 0;
        if (!flowNumber(flowValue(e, o.args[0]), lo) || !flowNumber(flowValue(e, o.args[1]), hi) || hi < lo) {
            flowReport(e, "Math.Random needs two whole numbers, low then high");
            return {};
        }
        // RandomNumber is 15 bits wide: a span it cannot reach, a fraction, or a number beyond 32 bits is refused
        if (lo != std::floor(lo) || hi != std::floor(hi) || lo < -2147483647.0 || hi > 2147483647.0 || hi - lo >= 32768.0) {
            flowReport(e, "Math.Random needs whole numbers within 32 bits, at most 32768 values apart");
            return {};
        }
        const long span = static_cast<long>(hi) - static_cast<long>(lo) + 1;
        return std::to_string(static_cast<long>(lo) + RandomNumber(span));   // the game's own random source, the one ABL's random uses
    }
    }
    return {};
}

// True when the unit's state is the one the line names (or, for NotInState, is not).
bool flowStateMatches(const MechBrainRuntime* rt, const BrainCondition& c) {
    return (std::strcmp(rt ? rt->currentState : "", c.stateName) == 0) != c.notIn;
}

// False, too, when a value could not be worked out (e.failed), under NOT as well.
bool flowCondition(FlowEval& e, const BrainCondition& c) {
    if (c.state) return flowStateMatches(e.warrior ? e.warrior->getBrainRuntime() : nullptr, c) != c.negate;
    const std::string a = flowValue(e, c.a), b = flowValue(e, c.b);
    double x = 0, y = 0;
    const int order = flowNumber(a, x) && flowNumber(b, y) ? (x > y) - (x < y) : (a > b) - (a < b);
    bool truth = false;
    switch (c.op) {
    case BrainCompare::Truth: truth = flowNumber(a, x) ? x != 0 : !a.empty(); break;
    case BrainCompare::Eq: truth = order == 0; break;
    case BrainCompare::Ne: truth = order != 0; break;
    case BrainCompare::Lt: truth = order < 0; break;
    case BrainCompare::Le: truth = order <= 0; break;
    case BrainCompare::Gt: truth = order > 0; break;
    case BrainCompare::Ge: truth = order >= 0; break;
    }
    return !e.failed && truth != c.negate;
}

// LET name = value: the text of the value, stored under the name in the unit's variables.
void flowLet(FlowEval& e, const BrainLine& l) {
    const std::string value = flowValue(e, l.cond.a);
    if (e.failed) return;
    if (!e.vars) { flowReport(e, "LET: this Special has no variable store"); return; }
    if (value.size() > 31) { flowReport(e, "LET: a value longer than 31 characters is not kept"); return; }
    if (!e.vars->set(l.let.c_str(), value.c_str(), VarScope::Unit)) flowReport(e, "LET: the unit's variable store is full");
}

// A mark that says "this order was given" is taken back, so the same order can be given again.
void flowClearMark(MechBrainRuntime* rt, unsigned idx) {
    for (int i = 0; i < rt->waitStateCount; ++i) {   // a WAIT of the branch waits again the next time the branch runs
        if (rt->waitStates[i].verbIndex != idx) continue;
        rt->waitStates[i] = rt->waitStates[--rt->waitStateCount];
        break;
    }
    for (int i = 0; i < rt->flowFiredCount; ++i) {
        if (rt->flowFiredIdx[i] != idx) continue;
        for (int k = i + 1; k < rt->flowFiredCount; ++k) rt->flowFiredIdx[k - 1] = rt->flowFiredIdx[k];
        --rt->flowFiredCount;
        break;
    }
    if (bridgeLineFired(rt->varStore, idx)) {
        char key[32], value[16];
        bridgeLineKey(idx, key);
        std::snprintf(value, sizeof(value), "%u", bridgeLineWord(rt->varStore, idx) & ~(1u << (idx % 32)));
        rt->varStore.set(key, value, VarScope::Unit);
    }
}
void flowClearMarks(MechBrainRuntime* rt, size_t from, size_t to) {
    for (size_t i = from; i < to; ++i) flowClearMark(rt, static_cast<unsigned>(i));
}

}  // namespace

// Applies the effect verbs of one special body. The gates, the per-verb prelude and the effect chain skeleton stay
// here; each effect handler body is a helper above, run in the original order. A handler that ends the body
// returns true and the orchestrator returns appliedEffect.
namespace {
// What one run of a root body shares with the bodies it calls: the unit, the marks, the one counter of bridge calls and the
// cycle guard.
struct ApplyRun {
    MechWarrior*       warrior = nullptr;
    int                wid = 0;
    VarStore*          varStore = nullptr;
    const SpecialIndex* index = nullptr;
    MechBrainRuntime*  runtime = nullptr;     // the intent queue of the unit (gate ON)
    MechBrainRuntime*  flowRt = nullptr;      // the marks and waits
    bool               flowActive = false;
    bool               varGate = false, callGate = false, fsmGate = false;
    bool               appliedEffect = false;
    bool               waiting = false;       // a WAIT of the root or of a called body has not opened: the run is not finished
    int                bridgeCalls = 0;
    std::vector<std::string> visited;
    std::vector<size_t> skipped;              // Specials named by a Call line that was skipped or cleared, and those they call
    std::vector<size_t> kept;                 // Specials a Call line that the run did not reach names, and those they call
    std::vector<std::pair<const void*, size_t>> decided;   // Call lines (body, line) that the run ran, skipped or cleared
    std::vector<size_t> ran;                // Specials a Call line ran in this run
};
// How a body ended: to its end, at its STOP (the caller goes on), or a Unit.SetState that ends the run of this step.
enum class BodyEnd { Done, Stopped, EndRun };

BodyEnd applyBodyLines(ApplyRun& run, const BrainSpecialBody& body, int calleeIndex, int depth, mc2::czstring callerKey);

// A Call line that the run ran, skipped or cleared is decided. One it did not reach (a STOP, a state word, a closed WAIT, a deferred
// read or a cap came first) keeps its callee's marks, as a plain line that was not reached keeps its own.
bool callDecided(const ApplyRun& run, const BrainSpecialBody& body, size_t line) {
    for (const auto& d : run.decided)
        if (d.first == body.lines.get() && d.second == line) return true;
    return false;
}

void decideCall(ApplyRun& run, const BrainSpecialBody& body, size_t line) {
    if (!callDecided(run, body, line)) run.decided.emplace_back(body.lines.get(), line);
}

// The Special `at` and, through its Call lines, every Special it reaches are to be taken back when no Call line of this run ran them: their
// marks belong to the Special, so a skipped Call line cannot clear them while another one runs the same Special. Each Special is walked once.
void collectSkipped(ApplyRun& run, size_t at) {
    for (const size_t known : run.skipped)
        if (known == at) return;
    run.skipped.push_back(at);
    const BrainSpecialBody& body = (*run.index)[at].body;
    for (size_t i = 0; body.lines && i < body.lines->size(); ++i) {
        char callKey[128];
        if (!parseCallVerbKey((*body.lines)[i].name.c_str(), callKey)) continue;
        if (const SpecialIndexEntry* target = specialIndexFind(*run.index, callKey))
            collectSkipped(run, static_cast<size_t>(target - run.index->data()));
    }
}

// Takes back the marks of the lines [from, to) of a body whose marks start at `base`; a Call line among them takes its callee's back at
// the end of the run, unless the run ran that callee.
void clearLineMarks(ApplyRun& run, const BrainSpecialBody& body, unsigned base, size_t from, size_t to, int) {
    if (!run.flowRt) return;
    const size_t end = std::min(to, body.lines ? body.lines->size() : size_t{0});
    for (size_t i = from; i < end; ++i) {
        flowClearMark(run.flowRt, base + static_cast<unsigned>(i));
        char callKey[128];
        if (run.index && parseCallVerbKey((*body.lines)[i].name.c_str(), callKey)) {
            decideCall(run, body, i);
            if (const SpecialIndexEntry* target = specialIndexFind(*run.index, callKey))
                collectSkipped(run, static_cast<size_t>(target - run.index->data()));
        }
    }
}

void keepUndecidedCallees(ApplyRun& run, const BrainSpecialBody& body, bool all) {
    for (size_t i = 0; run.index && body.lines && i < body.lines->size(); ++i) {
        char callKey[128];
        if (!parseCallVerbKey((*body.lines)[i].name.c_str(), callKey)) continue;
        if (!all && callDecided(run, body, i)) continue;
        const SpecialIndexEntry* target = specialIndexFind(*run.index, callKey);
        if (!target) continue;
        const size_t at = static_cast<size_t>(target - run.index->data());
        bool known = false;
        for (const size_t k : run.kept) known = known || k == at;
        if (known) continue;
        run.kept.push_back(at);
        keepUndecidedCallees(run, target->body, true);
    }
}

// The end of a run: the callees that a skipped Call line named and no Call line ran or left unreached give their orders again when
// they are reached.
void clearSkippedCallees(ApplyRun& run) {
    if (!run.flowRt || !run.index) return;
    for (const size_t at : run.skipped) {
        bool ran = false;
        for (const size_t r : run.ran) ran = ran || r == at;
        for (const size_t r : run.kept) ran = ran || r == at;
        if (ran || at >= 255) continue;
        const BrainSpecialBody& body = (*run.index)[at].body;
        const size_t count = std::min<size_t>(256, body.lines ? body.lines->size() : 0);
        for (size_t i = 0; i < count; ++i) flowClearMark(run.flowRt, (static_cast<unsigned>(at) + 1u) * 256u + static_cast<unsigned>(i));
    }
}

// The key of the root body when the caller gave none (a unit's own body): the entry whose compiled lines it shares.
const char* rootKeyOf(const BrainSpecialBody& body, const SpecialIndex* index) {
    if (!index || !body.lines) return "";
    for (const SpecialIndexEntry& e : *index)
        if (e.body.lines == body.lines) return e.key.c_str();
    return "";
}

// A TechSpecial.Call line of a body that runs: the called body gives its orders through the same marks as the root.
// Returns false when nothing was run (the caller goes on with the next line).
bool runCall(ApplyRun& run, const BrainSpecialBody& body, size_t vi, mc2::czstring callerKey, int depth, BodyEnd& end) {
    const char* vp = (*body.lines)[vi].name.c_str();
    const int wid = run.wid;
    char callKey[128];
    if (!parseCallVerbKey(vp, callKey)) {
        std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=<parse-fail> wid=%d\n", callerKey ? callerKey : "root", wid);
        std::fflush(stderr);
        return false;
    }
    if (depth >= kCallChainMaxDepth) {
        std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_DEPTH] depth=%d max=%d wid=%d\n", depth + 1, kCallChainMaxDepth, wid);
        std::fflush(stderr);
        return false;
    }
    for (const std::string& vis : run.visited) {
        if (vis == callKey) {
            std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_CYCLE] from=%s to=%s depth=%d wid=%d\n", callerKey ? callerKey : "root", callKey, depth + 1, wid);
            std::fflush(stderr);
            return false;
        }
    }
    const SpecialIndexEntry* target = specialIndexFind(*run.index, callKey);
    if (!target) {
        std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=%s wid=%d\n", callerKey ? callerKey : "root", callKey, wid);
        std::fflush(stderr);
        return false;
    }
    std::fprintf(stderr, "[BRAIN_DISPATCH_CALL] from=%s to=%s depth=%d wid=%d\n", callerKey ? callerKey : "root", callKey, depth + 1, wid);
    std::fflush(stderr);
    const size_t calleeIndex = static_cast<size_t>(target - run.index->data());
    auto say = [&](const std::string& reason) {
        if (vi < body.where.size()) techScriptMessage(body.where[vi].file, body.where[vi].line, reason, callerKey ? callerKey : "");
        else techScriptMessage("specials", 0, reason, callerKey ? callerKey : "");
    };
    if (calleeIndex >= 255) { say(std::string(callKey) + ": the 256th Special of a file or a later one cannot be called; it does not run"); return false; }
    if (!target->body.lines || target->body.lines->size() != target->body.verbs.size()) {
        if (!target->body.verbs.empty()) std::fprintf(stderr, "[BRAIN_DISPATCH] wid=%d: a body that was never compiled does not run\n", wid);
        return false;
    }
    run.visited.push_back(std::string(callKey));
    run.ran.push_back(calleeIndex);
    end = applyBodyLines(run, target->body, static_cast<int>(calleeIndex), depth + 1, target->key.c_str());
    run.visited.pop_back();
    return true;
}
}  // namespace

// The lines of one body: the root (calleeIndex -1) or a body it calls. Marks of a called body are (calleeIndex + 1) * 256 + line; the
// root keeps its plain line numbers.
namespace {
BodyEnd applyBodyLines(ApplyRun& run, const BrainSpecialBody& body, int calleeIndex, int depth, mc2::czstring callerKey) {
    MechWarrior* warrior = run.warrior;
    const int wid = run.wid;
    VarStore* varStore = run.varStore;
    const SpecialIndex* index = run.index;
    MechBrainRuntime* runtime = run.runtime;
    MechBrainRuntime* flowRt = run.flowRt;
    const bool flowActive = run.flowActive;
    const bool varGate = run.varGate, callGate = run.callGate, fsmGate = run.fsmGate;
    bool& appliedEffect = run.appliedEffect;
    int& bridgeCalls = run.bridgeCalls;
    std::vector<std::string>& visited = run.visited;
    const unsigned markBase = calleeIndex >= 0 ? (static_cast<unsigned>(calleeIndex) + 1u) * 256u : 0u;
    // A body that calls others cannot mark a line past 255: the mark of a called body would be taken for it.
    const bool lineCut = calleeIndex >= 0 || !body.called.empty();
    // BRAIN-FSM-1K-A: stateGateOpen — stack-local, reset true at body entry.
    // Unit.InState / Unit.NotInState set this false on mismatch; subsequent verbs are skipped.
    // ONE continue check at top of loop; the 6 effect handlers are UNCHANGED.
    bool stateGateOpen = true;

    // BRAINSPECIAL-FLOW-WAIT-1: flow gating locals.
    // flowGateOpen closes at an unsatisfied WAIT/WAIT_UNTIL (verbs after it skip this
    // tick) and re-opens on the next body dispatch (re-execution model). flowRt holds
    // the wait latches + per-verb-index refire guard. Gate OFF: all of this is inert
    // (the scanner never emits flow verbs).
    const std::vector<BrainLine>& lines = *body.lines;
    bool flowGateOpen = true;
    int  verbIdx = -1;
    // Kept between lines: the line before was an InState / NotInState line; the last IF that was false jumped to this line;
    // bridge calls of this unit in this step (DO lines and reads in conditions and LET values).
    bool lastWasState = false, landed = false, sawState = false;
    const auto evaluator = [&](size_t at) {
        FlowEval ev;
        ev.warrior = warrior; ev.vars = varStore; ev.special = callerKey; ev.body = &body; ev.vi = at; ev.calls = &bridgeCalls;
        return ev;
    };

    if (flowActive && fsmGate) {
        // The marks of the lines of every state section that is not the unit's state are taken back first: a STOP, a WAIT
        // or a deferred read can end the step before the loop reaches them.
        bool sectionOpen = true, previousWasState = false;
        for (size_t i = 0; i < lines.size(); ++i) {
            const bool st = lines[i].kind == BrainLineKind::State;
            if (!st && !sectionOpen) clearLineMarks(run, body, markBase, i, i + 1, depth);
            if (st) sectionOpen = (sectionOpen || !previousWasState) && flowStateMatches(flowRt, lines[i].cond);
            previousWasState = st;
        }
    }

    struct KeepUnreached {
        ApplyRun& run;
        const BrainSpecialBody& body;
        ~KeepUnreached() { keepUndecidedCallees(run, body, false); }
    } keepUnreached{run, body};

    for (size_t vi = 0; vi < lines.size(); ++vi) {
        const BrainLine& l = lines[vi];
        const char* vp = l.name.c_str();
        ++verbIdx;  // BRAINSPECIAL-FLOW-WAIT-1: verb position in its body (wait-state key, through the mark)
        if (lineCut && vi >= 256) {
            const std::string why = "a body that calls others, or is called, runs only its first 256 lines; the rest does not run";
            if (vi < body.where.size()) techScriptMessage(body.where[vi].file, body.where[vi].line, why, callerKey ? callerKey : "");
            else techScriptMessage("specials", 0, why, callerKey ? callerKey : "");
            break;
        }
        const unsigned mark = markBase + static_cast<unsigned>(verbIdx);   // what saves and the waits know this line by

        // An InState / NotInState line is evaluated even when the gate is closed, and it opens a new
        // section unless the line before it was one too (those lines together are the section's condition).
        const bool stateLine = fsmGate && l.kind == BrainLineKind::State;
        if (stateLine && !lastWasState) {
            stateGateOpen = true;
            if (sawState) flowGateOpen = true;   // a WAIT belongs to its section: the next section is not held by it
            sawState = true;
        }
        lastWasState = stateLine;
        const bool arrivedByJump = landed;
        landed = false;

        // BRAIN-FSM-1K-A: gate check — skip effect verbs after a failed InState/NotInState. The marks of the lines of
        // a section that is not the unit's state are taken back, so they give their orders again on the next entry.
        if (!stateGateOpen && !stateLine) {
            if (flowActive) clearLineMarks(run, body, markBase, vi, vi + 1, depth);
            continue;
        }

        // BRAINSPECIAL-FLOW-WAIT-1: sequence gate — skip verbs after an unsatisfied WAIT.
        if (!flowGateOpen) continue;

        // BRAINSPECIAL-FLOW-WAIT-1: per-verb-index refire guard — an effect verb that
        // already fired under flow gating is skipped on subsequent re-dispatches
        // (only effect indexes are ever marked).
        if (flowActive && flowVerbFired(flowRt, static_cast<uint16_t>(mark))) continue;

        // TechSpecial.Call: a flow-active run runs the called body; without the flow gate it is only traced.
        if (callGate && std::strncmp(vp, "TechSpecial.Call", 16) == 0 &&
            (vp[16] == ' ' || vp[16] == '\t' || vp[16] == '\0')) {
            if (flowActive) {
                BodyEnd end = BodyEnd::Done;
                decideCall(run, body, vi);
                if (runCall(run, body, vi, callerKey, depth, end) && end == BodyEnd::EndRun) return BodyEnd::EndRun;
                if (bridgeCalls > kBridgeCallsPerStep) break;
                continue;
            }
            char callKey[128];
            if (!parseCallVerbKey(vp, callKey)) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=<parse-fail> wid=%d\n",
                             callerKey ? callerKey : "root", wid);
                std::fflush(stderr);
                continue;
            }
            if (kCallChainMaxDepth < 1) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_DEPTH] depth=1 max=%d wid=%d\n",
                             kCallChainMaxDepth, wid);
                std::fflush(stderr);
                continue;
            }
            bool cycle = false;
            for (const std::string& vis : visited) {
                if (vis == callKey) { cycle = true; break; }
            }
            if (cycle) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_CYCLE] from=%s to=%s depth=1 wid=%d\n",
                             callerKey ? callerKey : "root", callKey, wid);
                std::fflush(stderr);
                continue;
            }
            const SpecialIndexEntry* target = specialIndexFind(*index, callKey);
            if (!target) {
                std::fprintf(stderr, "[BRAIN_DISPATCH_CALL_UNKNOWN] from=%s target=%s wid=%d\n",
                             callerKey ? callerKey : "root", callKey, wid);
                std::fflush(stderr);
                continue;
            }
            std::fprintf(stderr, "[BRAIN_DISPATCH_CALL] from=%s to=%s depth=1 wid=%d\n",
                         callerKey ? callerKey : "root", callKey, wid);
            std::fflush(stderr);
            // Recurse trace-only (1A: no effects in chained bodies).
            visited.push_back(std::string(callKey));
            executeSpecialBody_TraceOnlyChained(target->body, wid, *index,
                                                 1, visited, callKey, varStore);
            visited.pop_back();
            continue;
        }

        // When DISPATCH_VAR=1, intercept Var.Set / Var.Get before other dispatch.
        if (varGate) {
            if (std::strncmp(vp, "Var.Set", 7) == 0 || std::strncmp(vp, "Var.Get", 7) == 0) {
                char key[32], value[32];
                uint8_t scope = 0;
                bool ok = parseVarVerb(vp, key, value, &scope);
                if (!ok) {
                    std::fprintf(stderr, "[BRAIN_DISPATCH_VAR_PARSE_FAIL] verb=%s wid=%d (malformed)\n", vp, wid);
                    std::fflush(stderr);
                    continue;
                }
                bool isSet = (std::strncmp(vp, "Var.Set", 7) == 0);
                if (isSet)
                    handleVarSet(key, value, scope, varStore, wid);
                else
                    handleVarGet(key, scope, varStore, wid);
                continue;
            }
        }
        // DISPATCH-EFFECT-UNITEJECT-1: alias resolution before effect dispatch.
        const char* vpCanon = aliasToCanonical(vp);

        // BRAINSPECIAL-FLOW-WAIT-1: flow verbs (WAIT / WAIT_UNTIL / STOP).
        // SPEC-DELTA (documented in .claude/TECHSCRIPT-GAP-CLOSURE-1.md #7/#8): WAIT is
        // NOT VM-blocking — the body re-executes every deterministic brain tick; an
        // unsatisfied WAIT closes the sequence gate for the verbs after it, then latches
        // open. WAIT_UNTIL gates on a Var condition. STOP ends this tick's execution.
        // A called body runs through runCall with the same gates.
        if (flowActive) {
            // IF / ELSE IF / ELSE / ENDIF jump by the links made at load; LET stores a value. A step that
            // makes more bridge calls than kBridgeCallsPerStep stops here.
            if (l.kind == BrainLineKind::EndIf) continue;
            if ((l.kind == BrainLineKind::Else || l.kind == BrainLineKind::ElseIf) && !arrivedByJump) {
                // the branch before this one ran: the rest of the chain is skipped and takes its marks back
                clearLineMarks(run, body, markBase, vi + 1, static_cast<size_t>(l.end), depth);
                vi = static_cast<size_t>(l.end) - 1;
                verbIdx = static_cast<int>(vi);
                continue;
            }
            if (l.kind == BrainLineKind::Else) continue;
            if (l.kind == BrainLineKind::If || l.kind == BrainLineKind::ElseIf) {
                FlowEval ev = evaluator(vi);
                const bool truth = flowCondition(ev, l.cond);
                if (bridgeCalls > kBridgeCallsPerStep || ev.failed) break;   // a condition that cannot be worked out is no "false"
                if (truth) {
                    clearLineMarks(run, body, markBase, static_cast<size_t>(l.next), static_cast<size_t>(l.end), depth);   // the other branches give their orders again
                    continue;
                }
                // false: the lines of this branch give their orders again when it is true again
                clearLineMarks(run, body, markBase, vi + 1, static_cast<size_t>(l.next), depth);
                vi = static_cast<size_t>(l.next) - 1;
                verbIdx = static_cast<int>(vi);
                landed = true;
                continue;
            }
            if (l.kind == BrainLineKind::Let) {
                FlowEval ev = evaluator(vi);
                flowLet(ev, l);
                if (bridgeCalls > kBridgeCallsPerStep || ev.failed) break;
                continue;
            }
            if (l.kind == BrainLineKind::WaitUntil) {
                BrainWaitState* ws = flowFindOrCreateWaitState(flowRt, static_cast<uint16_t>(mark));
                if (!ws) {
                    std::fprintf(stderr, "[BRAIN_FLOW_WAIT_OVERFLOW] idx=%d cap=%d wid=%d (WAIT_UNTIL skipped)\n",
                                 verbIdx, MechBrainRuntime::kBrainWaitCap, wid);
                    std::fflush(stderr);
                    { FlowEval ev = evaluator(vi); flowReport(ev, "more than 16 WAIT / WAIT_UNTIL lines in one body and the Specials it calls; this WAIT_UNTIL does not wait"); }
                    continue;
                }
                if (ws->satisfied) continue;   // latched open — sequence proceeds
                if (l.malformed) {
                    if (!ws->armed)
                        std::fprintf(stderr, "[BRAIN_FLOW_WAIT_UNTIL_PARSE_FAIL] verb=%s wid=%d (closed; malformed)\n", vp, wid);
                    ws->armed = 1;
                    flowGateOpen = false;
                    continue;
                }
                // The evaluator of IF decides every condition; the key= val= traces stay for the old form
                FlowEval ev = evaluator(vi);
                const bool truth = flowCondition(ev, l.cond);
                if (bridgeCalls > kBridgeCallsPerStep || ev.failed) break;
                const bool oldForm = !l.cond.state && !l.cond.negate && l.cond.op == BrainCompare::Eq &&
                                     l.cond.a.kind == BrainOperand::Kind::Var && l.cond.b.kind == BrainOperand::Kind::Text;
                const char* wKey = l.cond.a.text.c_str();
                const char* wVal = l.cond.b.text.c_str();
                const char* cur = oldForm ? flowVariable(ev, l.cond.a) : "";
                if (truth) {
                    ws->satisfied = 1;
                    if (oldForm) std::fprintf(stderr, "[BRAIN_FLOW_WAIT_UNTIL_DONE] idx=%d key=%s val=%s wid=%d\n", verbIdx, wKey, cur, wid);
                    else std::fprintf(stderr, "[BRAIN_FLOW_WAIT_UNTIL_DONE] idx=%d cond=%s wid=%d\n", verbIdx, vpCanon + 10, wid);
                    std::fflush(stderr);
                    continue;            // gate stays open — verbs after run THIS tick
                }
                if (!ws->armed) {
                    ws->armed = 1;       // one-time gated trace
                    if (oldForm) std::fprintf(stderr, "[BRAIN_FLOW_WAIT_UNTIL_GATED] idx=%d key=%s want=%s cur=%s wid=%d\n", verbIdx, wKey, wVal, cur, wid);
                    else std::fprintf(stderr, "[BRAIN_FLOW_WAIT_UNTIL_GATED] idx=%d cond=%s wid=%d\n", verbIdx, vpCanon + 10, wid);
                    std::fflush(stderr);
                }
                flowGateOpen = false;
                continue;
            }
            if (l.kind == BrainLineKind::Wait) {
                BrainWaitState* ws = flowFindOrCreateWaitState(flowRt, static_cast<uint16_t>(mark));
                if (!ws) {
                    std::fprintf(stderr, "[BRAIN_FLOW_WAIT_OVERFLOW] idx=%d cap=%d wid=%d (WAIT skipped)\n",
                                 verbIdx, MechBrainRuntime::kBrainWaitCap, wid);
                    std::fflush(stderr);
                    { FlowEval ev = evaluator(vi); flowReport(ev, "more than 16 WAIT / WAIT_UNTIL lines in one body and the Specials it calls; this WAIT does not wait"); }
                    continue;
                }
                if (ws->satisfied) continue;   // latched open
                if (!ws->armed) {
                    float sec = l.seconds;
                    if (l.malformed) {
                        std::fprintf(stderr, "[BRAIN_FLOW_WAIT_PARSE_FAIL] verb=%s wid=%d (opens; malformed)\n",
                                     vp, wid);
                        std::fflush(stderr);
                        ws->satisfied = 1;   // soft-fail OPEN
                        continue;
                    }
                    if (sec > 4294967.0f)
                        sec = 4294967.0f;
                    ws->armed      = 1;
                    ws->deadlineMs = brainWaitDeadlineMs(getBrainTimeMs(), sec);
                    std::fprintf(stderr, "[BRAIN_FLOW_WAIT_ARM] idx=%d sec=%g deadline=%u now=%u wid=%d\n",
                                 verbIdx, sec, ws->deadlineMs, getBrainTimeMs(), wid);
                    std::fflush(stderr);
                    flowGateOpen = false;
                    continue;
                }
                if (getBrainTimeMs() >= ws->deadlineMs) {
                    ws->satisfied = 1;
                    std::fprintf(stderr, "[BRAIN_FLOW_WAIT_DONE] idx=%d deadline=%u now=%u wid=%d\n",
                                 verbIdx, ws->deadlineMs, getBrainTimeMs(), wid);
                    std::fflush(stderr);
                    continue;            // gate stays open — verbs after run THIS tick
                }
                flowGateOpen = false;
                continue;
            }
            if (l.kind == BrainLineKind::Stop) {
                std::fprintf(stderr, "[BRAIN_FLOW_STOP] idx=%d wid=%d\n", verbIdx, wid);
                std::fflush(stderr);
                return BodyEnd::Stopped;    // ends this body: the root ends the run, a called body only itself
            }
        }

        // A mission Special gives no unit order: there is no unit to give it to.
        if (!warrior && (std::strncmp(vpCanon, "Unit.", 5) == 0 || std::strncmp(vpCanon, "OPORD.", 6) == 0 ||
                         std::strncmp(vpCanon, "Brain.", 6) == 0 || std::strncmp(vpCanon, "UnitQuery.", 10) == 0)) {
            const std::string why = std::string(vp) + ": a unit order; a mission Special has no unit";
            if (vi < body.where.size()) techScriptMessage(body.where[vi].file, body.where[vi].line, why, callerKey ? callerKey : "");
            else techScriptMessage("specials", 0, why, callerKey ? callerKey : "");
            continue;
        }

        // BRAINSPECIAL-ALIAS-1: compare via vpCanon (== verb text when no alias
        // resolution occurred — behavior-identical to the previous `verb ==` form).
        // An order that the full intent queue drops is not marked: it is given again at the next step.
        const bool queueWasFull = runtime && runtime->pendingIntentCount >= kBrainIntentCap;
        BrainVerbFrame f;
        f.vp = vp;
        f.vpCanon = vpCanon;
        if (std::strcmp(vpCanon, "Brain.CorePower false") == 0) {
            applyCorePower(warrior, wid, runtime, appliedEffect);
        } else if (std::strcmp(vpCanon, "Unit.Eject") == 0) {
            applyUnitEject(warrior, wid, runtime, appliedEffect);
        } else if (std::strcmp(vpCanon, "OPORD.CoreGuard") == 0) {
            applyCoreGuard(warrior, wid, runtime, appliedEffect);
        } else if (std::strncmp(vpCanon, "OPORD.CoreMoveTo", 16) == 0) {
            applyCoreMoveTo(warrior, wid, runtime, appliedEffect, f);
        } else if ((std::strncmp(vpCanon, "OPORD.CoreAttack", 16) == 0
                    || std::strncmp(vpCanon, "Brain.CoreAttack", 16) == 0)
                   && (vpCanon[16] == ' ' || vpCanon[16] == '\t' || vpCanon[16] == '\0')) {
            applyCoreAttack(warrior, wid, runtime, appliedEffect, f);
        } else if (std::strcmp(vpCanon, "Unit.Retreat") == 0) {
            applyUnitRetreat(warrior, wid, runtime, appliedEffect);
        } else if (std::strncmp(vpCanon, "Unit.ClearMoveOrders", 20) == 0 &&
                   (vpCanon[20] == ' ' || vpCanon[20] == '\0')) {
            applyClearMoveOrders(wid, runtime);
        } else if (std::strncmp(vpCanon, "UnitQuery.SetTargetpriority", 27) == 0 &&
                   (vpCanon[27] == ' ' || vpCanon[27] == '\0')) {
            applySetTargetPriority(wid, runtime, f);
        } else if (s_brainPatrolGate() && std::strncmp(vpCanon, "OPORD.CorePatrol", 16) == 0 &&
                   (vpCanon[16] == ' ' || vpCanon[16] == '\t' || vpCanon[16] == '\0')) {
            const auto idx = static_cast<uint16_t>(mark);
            // The fired mark belongs to the running body, so another body or event instance is not held back by it.
            if (flowRt && flowVerbFired(flowRt, idx)) continue;
            const bool starting = runtime && !runtime->patrolActive;
            applyCorePatrol(warrior, wid, runtime, appliedEffect, f);
            if (starting && runtime->patrolActive && !runtime->patrolLoop && flowRt) { if (!flowMarkFired(flowRt, idx)) { FlowEval ev = evaluator(vi); flowReport(ev, "more than 64 orders are marked as given for this unit; this patrol is not marked"); } }
        } else if (fsmGate && std::strncmp(vpCanon, "Unit.SetState", 13) == 0 &&
                   (vpCanon[13] == ' ' || vpCanon[13] == '\t' || vpCanon[13] == '\0')) {
            if (applySetState(warrior, wid, f)) return BodyEnd::EndRun;
        } else if (fsmGate && std::strcmp(vpCanon, "Unit.SetStatePrev") == 0) {
            if (applySetStatePrev(warrior, wid)) return BodyEnd::EndRun;
        } else if (stateLine) {   // BRAIN-FSM-1K-A: the lines after it run only in (not in) the state
            const bool open = flowStateMatches(flowRt, l.cond);
            if (!open) stateGateOpen = false;
            std::fprintf(stderr, "[BRAIN_FSM_%s] state=%s match=%d wid=%d\n", l.cond.notIn ? "NOTINSTATE" : "INSTATE", l.cond.stateName, open != l.cond.notIn, wid);
            std::fflush(stderr);
        } else if (fsmGate && std::strncmp(vpCanon, "Unit.SetStateIf", 15) == 0 &&
                   (vpCanon[15] == ' ' || vpCanon[15] == '\t' || vpCanon[15] == '\0')) {
            if (applySetStateIf(warrior, wid, varStore, varGate, f)) return BodyEnd::EndRun;
        } else if (isRecognizedVerb(vpCanon)) {
            // Recognized but no effect implemented this slice — trace only.
            std::fprintf(stderr, "[BRAIN_DISPATCH] verb=%s wid=%d (apply-mode: no effect this verb)\n", vp, wid);
            std::fflush(stderr);
        } else {
            // TechScript bridge (order 1986): an old script command under its own name. Once per DO line (the fired mark).
            const unsigned bridgeIdx = mark;
            if (flowRt && bridgeLineFired(flowRt->varStore, bridgeIdx)) continue;
            if (!flowRt || !bridgeLineCanRecord(flowRt->varStore, bridgeIdx) || (calleeIndex < 0 && bridgeIdx >= 256)) {
                // no place to record that this line ran: it would repeat every tick, so it does not run
                if (l.bridge) {
                    const std::string why = flowRt ? "the unit's variable store is full or the line is beyond the 256 a body may hold; it does not run"
                                                   : "the unit has no brain runtime to record that this line ran; it does not run";
                    if (vi < body.where.size()) techScriptMessage(body.where[vi].file, body.where[vi].line, why, callerKey ? callerKey : "");
                    else techScriptMessage("specials", 0, why, callerKey ? callerKey : "");
                    continue;
                }
            }
            FlowEval bridgeEval = evaluator(vi);
            if (bridgeCalls >= kBridgeCallsPerStep) {   // the 65th call is not made
                flowReport(bridgeEval, "more than 64 bridge calls in one step; the body stops");
                break;
            }
            // `self` is the unit's id and a var name the text it holds, wherever an argument stands
            const std::string bridgeLine = l.bridge ? flowCommand(bridgeEval, l.name, l.args) : l.name;
            if (bridgeEval.failed || bridgeCalls >= kBridgeCallsPerStep) {   // the arguments may have used the last slot
                if (!bridgeEval.failed) flowReport(bridgeEval, "more than 64 bridge calls in one step; the body stops");
                break;
            }
            bool bridgeDropped = false;
            if (dispatchBridgeVerb(bridgeLine.c_str(), warrior, wid, runtime, varStore, callerKey, body, vi, &bridgeDropped)) {
                if (flowRt && !bridgeDropped) bridgeLineMarkFired(flowRt->varStore, bridgeIdx);   // a dropped order is given again
                if (++bridgeCalls > kBridgeCallsPerStep) {
                    flowReport(bridgeEval, "more than 64 bridge calls in one step; the body stops");
                    break;
                }
                continue;
            }
            const std::string nearest = techscript::bridgeNearest(vp);
            reportUnknownVerb(body, vi, nearest.empty() ? vp : (std::string(vp) + " (nearest: " + nearest + ")").c_str());
        }

        // BRAINSPECIAL-FLOW-WAIT-1: mark GENERAL-slot effect verbs fired (per-verb-index
        // refire guard for the every-tick re-dispatch under flow gating). Marked whether
        // or not the order soft-failed — matching the class-level once-guard semantics
        // (warrior.cpp pre-sets its flags before Apply on the non-flow path too).
        // Verbs that `continue` above (Call/Var/flow) never reach here — none are effects.
        if (flowActive && isGeneralEffectVerbToken(vpCanon) && !queueWasFull)
            if (!flowMarkFired(flowRt, static_cast<uint16_t>(mark))) { FlowEval ev = evaluator(vi); flowReport(ev, "more than 64 orders are marked as given for this unit; this one is not marked and is given again every step"); }
    }

    if (!flowGateOpen) run.waiting = true;
    return BodyEnd::Done;
}
}  // namespace

bool executeSpecialBody_Apply(const BrainSpecialBody& body, MechWarrior* warrior, int wid,
                               VarStore* varStore, const SpecialIndex* index,
                               mc2::czstring callerKey, MechBrainRuntime* flowState, bool* finished) {
    if (finished) *finished = false;
    if (!body.lines || body.lines->size() != body.verbs.size()) {
        if (!body.verbs.empty()) std::fprintf(stderr, "[BRAIN_DISPATCH] wid=%d: a body that was never compiled does not run\n", wid);
        return false;
    }
    ApplyRun run;
    run.warrior = warrior;
    run.wid = wid;
    run.varStore = varStore;
    run.index = index;
    // BRAIN-DECISION-INTENT-QUEUE-1: get runtime for intent emit (gate ON only).
    run.runtime = (warrior && s_intentQueueEnabled()) ? warrior->getBrainRuntime() : nullptr;
    run.flowRt = flowState ? flowState : warrior ? warrior->getBrainRuntime() : nullptr;
    run.flowActive = run.flowRt != nullptr && brainFlowActiveForBody(body);
    run.varGate = s_dispatchVarGate();
    run.callGate = s_dispatchCallGate() && (index != nullptr);
    run.fsmGate = s_brainFsmGate();
    // Per-tick visited set for the cycle guard: the root's own key too, also for a unit's body (its caller passes none).
    const char* rootKey = callerKey && callerKey[0] != '\0' ? callerKey : rootKeyOf(body, index);
    if (rootKey[0] != '\0') run.visited.push_back(std::string(rootKey));
    const BodyEnd end = applyBodyLines(run, body, -1, 0, callerKey);
    clearSkippedCallees(run);
    // A STOP of the root or the end of its lines finishes the run unless a WAIT of the root or of a called body is still closed.
    if (finished) *finished = end == BodyEnd::EndRun || !run.waiting;
    return run.appliedEffect;
}

// ---------------------------------------------------------------------------
// BRAIN-DECISION-INTENT-QUEUE-1: commitBrainIntents
//
// COMMIT PHASE — the ONLY function that calls warrior->setGeneralTacOrder() when
// MC2_BRAIN_INTENT_QUEUE=1.  Called right after executeSpecialBody_Apply returns
// (inline, same thread, this rung).  Drains runtime->pendingIntents[] and for each
// intent reconstructs a TacticalOrder and calls warrior->setGeneralTacOrder().
// DISPATCH-INTENT-CLEARMOVEORDERS-1: also the ONLY function that may call
// warrior->clearMoveOrders() (CLEAR_MOVE intents) — a movement scrub, not a slot order,
// so it is handled before the orderType switch and does not count toward the 6 verbs.
// UNITQUERY-SETTARGETPRIORITY-1: likewise the ONLY function that may call
// warrior->setTargetPriority() (TARGET_POLICY intents); also handled before the switch.
//
// FORBIDDEN-CALL GUARD (commit phase): this function and only this function may call
// warrior->setGeneralTacOrder() when gate ON.  The verb handlers in
// executeSpecialBody_Apply must NOT call setGeneralTacOrder when gate ON.
//
// MOVETO reconstruction mirrors missiongui.cpp:4161 (same as the gate-OFF path above).
// ATTACK reconstruction mirrors missiongui.cpp:2805.
// All other verbs: simple init(ORDER_ORIGIN_SELF, orderType).
//
// Emits: [BRAIN_INTENT_COMMIT] verb=<v> order=<type> tick=<brainTick> wid=<W> per intent.
// After draining, resets pendingIntentCount to 0.
// warrior and runtime must be non-null (caller guards).
void commitBrainIntents(MechWarrior* warrior, MechBrainRuntime* runtime) {
    if (!warrior || !runtime) return;
    const int n = runtime->pendingIntentCount;
    std::optional<techscript::BridgeBatch> bridgeBatch;
    for (int i = 0; i < n; ++i) {
        const BrainOrderIntent& intent = runtime->pendingIntents[i];
        // DISPATCH-INTENT-CLEARMOVEORDERS-1: CLEAR_MOVE is a movement-queue scrub, not a
        // GENERAL-slot order. commitBrainIntents is the ONLY function the FORBIDDEN-CALL
        // contract permits to mutate warrior order/movement state, so the clearMoveOrders()
        // call lives here. Movement-only: does not touch patrol/FSM/Var/target state.
        if (intent.kind == BrainIntentKind::CLEAR_MOVE) {
            warrior->clearMoveOrders();
            std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=Unit.ClearMoveOrders order=CLEAR_MOVE tick=%u wid=%d\n",
                         intent.brainTick, intent.warriorId);
            std::fflush(stderr);
            continue;
        }
        // UNITQUERY-SETTARGETPRIORITY-1: TARGET_POLICY writes one target-priority list slot.
        // commitBrainIntents is the ONLY function permitted to call setTargetPriority (a clean
        // single-field setter — no order/movement side effects). WID-ordered like all commits.
        if (intent.kind == BrainIntentKind::TARGET_POLICY) {
            warrior->setTargetPriority(intent.policyArgs[0], intent.policyArgs[1],
                                       intent.policyArgs[2], intent.policyArgs[3], intent.policyArgs[4]);
            std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=UnitQuery.SetTargetpriority order=TARGET_POLICY slot=%d type=%d tick=%u wid=%d\n",
                         intent.policyArgs[0], intent.policyArgs[1], intent.brainTick, intent.warriorId);
            std::fflush(stderr);
            continue;
        }
        // TechScript bridge (order 1986): an old script command, made here in commit order with this unit selected.
        if (intent.kind == BrainIntentKind::BRIDGE) {
            if (!bridgeBatch) bridgeBatch.emplace(warrior);	// one selection for this unit's run of calls
            techscript::bridgeRun(intent.bridge, warrior);
            std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=Bridge.%s order=BRIDGE tick=%u wid=%d\n",
                         techscript::bridgeRows()[intent.bridge.row].name, intent.brainTick, intent.warriorId);
            std::fflush(stderr);
            continue;
        }
        switch (intent.orderType) {
            case TACTICAL_ORDER_POWERDOWN: {
                TacticalOrder o;
                o.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_POWERDOWN);
                warrior->setGeneralTacOrder(o, mc2::order_desk::OrderWriter::TechScriptVerb);
                std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=Brain.CorePower order=POWERDOWN tick=%u wid=%d\n",
                             intent.brainTick, intent.warriorId);
                std::fflush(stderr);
                break;
            }
            case TACTICAL_ORDER_EJECT: {
                TacticalOrder o;
                o.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_EJECT);
                warrior->setGeneralTacOrder(o, mc2::order_desk::OrderWriter::TechScriptVerb);
                std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=Unit.Eject order=EJECT tick=%u wid=%d\n",
                             intent.brainTick, intent.warriorId);
                std::fflush(stderr);
                break;
            }
            case TACTICAL_ORDER_GUARD: {
                TacticalOrder o;
                o.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_GUARD);
                warrior->setGeneralTacOrder(o, mc2::order_desk::OrderWriter::TechScriptVerb);
                std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=OPORD.CoreGuard order=GUARD tick=%u wid=%d\n",
                             intent.brainTick, intent.warriorId);
                std::fflush(stderr);
                break;
            }
            case TACTICAL_ORDER_MOVETO_POINT: {
                LocationNode moveNode;
                moveNode.location.x = intent.waypoint[0];
                moveNode.location.y = intent.waypoint[1];
                moveNode.location.z = intent.waypoint[2];
                moveNode.run  = true;
                moveNode.next = nullptr;
                TacticalOrder o;
                o.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_MOVETO_POINT, false);
                o.initWayPath(&moveNode);
                o.moveParams.wait = false;
                o.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
                o.pack(nullptr, nullptr);
                warrior->setGeneralTacOrder(o, mc2::order_desk::OrderWriter::TechScriptVerb);
                std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=OPORD.CoreMoveTo order=MOVETO_POINT pos=(%g %g %g) tick=%u wid=%d\n",
                             intent.waypoint[0], intent.waypoint[1], intent.waypoint[2],
                             intent.brainTick, intent.warriorId);
                std::fflush(stderr);
                break;
            }
            case TACTICAL_ORDER_ATTACK_OBJECT: {
                TacticalOrder o;
                o.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_ATTACK_OBJECT, false);
                o.targetWID = static_cast<long>(intent.targetWID);
                o.attackParams.type   = ATTACK_TO_DESTROY;
                o.attackParams.method = ATTACKMETHOD_RANGED;
                o.attackParams.range  = FIRERANGE_OPTIMAL;
                o.attackParams.pursue = true;
                o.moveParams.wayPath.mode[0] = TRAVEL_MODE_FAST;
                warrior->setGeneralTacOrder(o, mc2::order_desk::OrderWriter::TechScriptVerb);
                std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=OPORD.CoreAttack order=ATTACK_OBJECT targetWID=%d tick=%u wid=%d\n",
                             intent.targetWID, intent.brainTick, intent.warriorId);
                std::fflush(stderr);
                break;
            }
            case TACTICAL_ORDER_WITHDRAW: {
                TacticalOrder o;
                o.init(ORDER_ORIGIN_SELF, TACTICAL_ORDER_WITHDRAW, false);
                warrior->setGeneralTacOrder(o, mc2::order_desk::OrderWriter::TechScriptVerb);
                std::fprintf(stderr, "[BRAIN_INTENT_COMMIT] verb=Unit.Retreat order=WITHDRAW tick=%u wid=%d\n",
                             intent.brainTick, intent.warriorId);
                std::fflush(stderr);
                break;
            }
            default:
                std::fprintf(stderr, "[BRAIN_INTENT_COMMIT_UNKNOWN] order=%d tick=%u wid=%d\n",
                             static_cast<int>(intent.orderType), intent.brainTick, intent.warriorId);
                std::fflush(stderr);
                break;
        }
    }
    runtime->pendingIntentCount = 0;
}

// Player commander decisions live in the same per-pilot runtime as authored OPORDs.
// The caller commits the returned intent through the tick-stamped player ingress.
mc2::player::UnitIntent producePlayerIntent(MechWarrior* warrior,
        const glm::vec3& objective, long objectiveTarget, const mc2::player::SquadIntent& squad, float now) {
    auto* unit = warrior->getVehicle();
    warrior->setBrainRuntimeMode(BrainRuntimeMode::Enhanced);
    auto* runtime = warrior->getBrainRuntime();
    mc2::player::UnitIntent intent{static_cast<long>(unit->getWatchID()), mc2::player::Goal::Move, objective};
    const auto position = unit->getPosition();
    if (!runtime->postSet) {
        runtime->postPos[0] = position.x;
        runtime->postPos[1] = position.y;
        runtime->postPos[2] = position.z;
        runtime->postSet = true;
    }
    const glm::vec3 home{runtime->postPos[0], runtime->postPos[1], runtime->postPos[2]};
    const float distanceToGoal = glm::distance(position, objective);
    const float sideFightRange = std::max(200.0f, unit->getMaxFireRange());
    const bool objectiveChanged = runtime->playerBestDistance < 0
        || glm::distance(runtime->playerObjective, objective) > 300;
    if (objectiveChanged) {
        runtime->playerObjective = objective;
        runtime->playerBestDistance = distanceToGoal;
        runtime->playerProgressTime = now;
        runtime->playerProgressPosition = position;
        runtime->playerFightSince = -1;
        runtime->playerRecoverUntil = runtime->playerBypassUntil = 0;
        runtime->playerRecoveries = 0;
    }
    // A native route can move away from the goal while detouring around terrain.
    if (distanceToGoal < runtime->playerBestDistance - 40
        || glm::distance(position, runtime->playerProgressPosition) > 40) {
        runtime->playerBestDistance = distanceToGoal;
        runtime->playerProgressTime = now;
        runtime->playerProgressPosition = position;
    }

    float health = 0, maximum = 0, armor = 0, maxArmor = 0;
    for (int i = 0; i < unit->numBodyLocations; ++i) {
        health += unit->body[i].curInternalStructure;
        maximum += unit->body[i].maxInternalStructure;
    }
    for (int i = 0; i < unit->numArmorLocations; ++i) {
        armor += unit->armor[i].curArmor;
        maxArmor += unit->armor[i].maxArmor;
    }
    float ownThreat = 0;
    // Keep native path progress while travelling to the same intermediate leg.
    const auto retainWaypoint = [&](glm::vec3 desired) {
        const auto* current = warrior->getCurTacOrder();
        const auto* path = warrior->getMovePath();
        if (!objectiveChanged && current && current->origin == ORDER_ORIGIN_PLAYER
            && (warrior->getMovePathRequest() || (path && path->numSteps > 0))
            && current->code == TACTICAL_ORDER_MOVETO_POINT
            && current->moveParams.wayPath.numPoints == 1) {
            const glm::vec3 previous{current->moveParams.wayPath.points[0],
                current->moveParams.wayPath.points[1], current->moveParams.wayPath.points[2]};
            const auto remaining = previous - position;
            if (glm::length(remaining) > 150 && glm::length(remaining) < 2400
                && glm::dot(remaining, desired - position) > 0) return previous;
        }
        return desired;
    };
    glm::vec3 regroup = squad.rally;
    MoverPtr repair = nullptr, wounded = nullptr;
    float repairDistance = 1e30f, woundedScore = -1;
    for (long i = 0; i < Team::home->getRosterSize(); ++i) {
        auto* ally = Team::home->getMover(i);
        if (!ally || !ally->getExists() || ally->isDisabled() || ally->isDestroyed()
            || ally->getCommanderId() != unit->getCommanderId()) continue;
        if (ally->isRefit() && ally->getRefitPoints() > 0 && !ally->refitBuddyWID
            && unit->distanceFrom(ally->getPosition()) < repairDistance) {
            repair = ally;
            repairDistance = unit->distanceFrom(ally->getPosition());
        }
        if (ally->getObjectClass() == BATTLEMECH && ally->needsRefit() && !ally->refitBuddyWID) {
            float remaining = 0, total = 0;
            for (int loc = 0; loc < ally->numArmorLocations; ++loc) {
                if (loc < ally->numBodyLocations && ally->body[loc].damageState == IS_DAMAGE_DESTROYED) continue;
                remaining += ally->armor[loc].curArmor;
                total += ally->armor[loc].maxArmor;
            }
            bool urgent = total > 0 && remaining < total * 0.85f;
            for (int loc = 0; loc < ally->numBodyLocations; ++loc)
                urgent |= ally->body[loc].curInternalStructure > 0
                    && ally->body[loc].curInternalStructure < ally->body[loc].maxInternalStructure * 0.85f;
            for (long ammo = 0; ammo < ally->numAmmoTypes; ++ammo)
                urgent |= ally->ammoTypeTotal[ammo].curAmount < ally->ammoReachable(ammo) * 0.25f;
            const float score = (2.0f - (total > 0 ? remaining / total : 1.0f))
                / (50.0f + unit->distanceFrom(ally->getPosition()));
            if (urgent && score > woundedScore) { woundedScore = score; wounded = ally; }
        }
        if (ally->isRefit()) continue;
        if (unit->distanceFrom(ally->getPosition()) < 600)
            ownThreat += std::max(1.0f, static_cast<float>(ally->getThreatRating()));
    }
    if (unit->isRefit()) {
        if (!squad.extracting && wounded && unit->getRefitPoints() > 0) {
            intent.goal = mc2::player::Goal::Repair;
            intent.targetWatchId = wounded->getWatchID();
        } else intent.location = squad.extracting ? objective : regroup;
        return intent;
    }
    if (unit->isRecover()) {
        float nearest = 1e30f;
        for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
            auto* wreck = ObjectManager->getMover(i);
            if (!wreck || !wreck->getExists()
                || !mc2wreck::recoverable(wreck->getObjectClass() == BATTLEMECH, wreck->isDisabled(),
                       wreck->isDestroyed(), wreck->causeOfDeath)
                || wreck->recoverBuddyWID
                || !Team::home->teamLineOfSight(wreck->getPosition(), 0.0f)) continue;
            const float distance = unit->distanceFrom(wreck->getPosition());
            if (distance < nearest) {
                nearest = distance;
                intent.goal = mc2::player::Goal::Recover;
                intent.targetWatchId = wreck->getWatchID();
            }
        }
        if (!intent.targetWatchId) intent.location = regroup;
        return intent;
    }
    // Damaged units seek mission-provided support; resume only after repair.
    const bool withdrawing = !squad.extracting && (runtime->retreatEffectApplied
        || (maximum > 0 && health / maximum < (repair ? 0.85f : 0.55f))
        || (repair && maxArmor > 0 && armor / maxArmor < 0.6f));
    const bool repaired = repair && unit->getObjectClass() == BATTLEMECH && !unit->needsRefit();
    if (withdrawing && !repaired && ((maximum > 0 && health / maximum < 0.9f)
        || (maxArmor > 0 && armor / maxArmor < 0.9f))) {
        if (!runtime->retreatEffectApplied) runtime->playerRegroupUntil = now + 12;
        runtime->retreatEffectApplied = true;
        if (repair || now < runtime->playerRegroupUntil) {
            runtime->engageTargetWID = 0;
            intent.location = repair ? repair->getPosition()
                : glm::distance(position, regroup) > 200 ? regroup : home;
            intent.posture = mc2::player::Posture::Retreat;
            return intent;
        }
    } else runtime->retreatEffectApplied = false;
    std::array<int, MAX_CONTACTS_PER_TEAM> contacts{};
    const long count = unit->getContacts(contacts.data(), (1 | 64), CONTACT_SORT_DISTANCE);
    GameObjectPtr target = nullptr, weakTarget = nullptr, objectiveContact = nullptr;
    float best = -1, weakBest = -1, enemyThreat = 0;
    for (long i = 0; i < count; ++i) {
        auto* enemy = ObjectManager->get(contacts[i]);
        if (!enemy || !enemy->getExists() || enemy->isDisabled() || enemy->isDestroyed()
            || !unit->isEnemy(enemy->getTeam())) continue;
        const float distance = unit->distanceFrom(enemy->getPosition());
        if (distance > 1000) continue;
        runtime->playerLastContact = enemy->getPosition();
        const float threat = std::max(1.0f, static_cast<float>(enemy->getThreatRating()));
        if (distance < 800) enemyThreat += threat;
        const bool isObjective = enemy->getWatchID() == objectiveTarget;
        if (squad.extracting && !isObjective) continue;
        if (isObjective) objectiveContact = enemy;
        const glm::vec3 route = objective - position;
        const float fraction = std::clamp(glm::dot(enemy->getPosition() - position, route)
            / std::max(1.0f, glm::dot(route, route)), 0.0f, 1.0f);
        const float routeDistance = glm::distance(enemy->getPosition(), position + fraction * route);
        const bool blocksRoute = distance < std::max(200.0f, sideFightRange) && routeDistance < 400;
        if (!isObjective && (!unit->lineOfSight(enemy) || (!blocksRoute && enemy->getWatchID() != squad.targetWatchId)
            || now < runtime->playerBypassUntil)) continue;
        float condition = 1.0f;
        if (enemy->isMover()) {
            auto* mover = static_cast<Mover*>(enemy);
            float remaining = 0, total = 0;
            for (int loc = 0; loc < mover->numBodyLocations; ++loc) {
                remaining += mover->body[loc].curInternalStructure;
                total += mover->body[loc].maxInternalStructure;
            }
            if (total > 0) condition = remaining / total;
        }
        // Preserve distance-weighted threat selection; finish weakened threats first.
        const float score = (1.0f + static_cast<float>(enemy->getThreatRating())
            + static_cast<float>(enemy->getCurCV()) * 0.01f) / (100.0f + distance)
            + (enemy->getWatchID() == squad.targetWatchId ? 1000.0f : 0.0f);
        const float weakScore = score / (0.75f + 0.25f * condition);
        if (weakScore > weakBest) { weakBest = weakScore; weakTarget = enemy; }
        if (score > best) { best = score; target = enemy; }
    }
    if (enemyThreat > ownThreat * 1.5f && weakTarget) target = weakTarget;
    if (unit->isGuardTower()) {
        if (target && unit->distanceFrom(target->getPosition()) <= sideFightRange) {
            intent.goal = mc2::player::Goal::Attack;
            intent.targetWatchId = target->getWatchID();
            intent.posture = mc2::player::Posture::Engage;
            intent.longRange = true;
        } else intent.location = position;
        return intent;
    }
    if (objectiveTarget && (runtime->engageTargetWID == objectiveTarget
        || (runtime->playerFightSince >= 0 && now - runtime->playerFightSince >= 45))) {
        auto* goal = ObjectManager->getByWatchID(objectiveTarget);
        // Authored structure objectives are known locations; moving enemies must be detected.
        if (goal && goal->getExists() && !goal->isDestroyed()
            && (!goal->isMover() || goal == objectiveContact)) target = goal;
    }
    if (target) {
        float remaining = -target->getDamage();
        if (target->isMover()) {
            auto* mover = static_cast<Mover*>(target);
            remaining = 0;
            for (int loc = 0; loc < mover->numArmorLocations; ++loc) remaining += mover->armor[loc].curArmor;
            for (int loc = 0; loc < mover->numBodyLocations; ++loc) remaining += mover->body[loc].curInternalStructure;
        }
        const bool sameTarget = runtime->playerHealthTarget == target->getWatchID();
        if (!runtime->playerHealthTarget || (sameTarget && remaining < runtime->playerTargetHealth - 0.01f)) {
            runtime->playerProgressTime = now;
            runtime->playerBestDistance = distanceToGoal;
            runtime->playerRecoverUntil = 0;
        } else if (!sameTarget && unit->distanceFrom(target->getPosition()) < 450) {
            runtime->playerRecoverUntil = 0; // Defend against a newly encountered close threat.
        }
        runtime->playerHealthTarget = target->getWatchID();
        runtime->playerTargetHealth = remaining;
    } else runtime->playerHealthTarget = 0;
    if (target && target->getWatchID() != objectiveTarget) {
        if (runtime->playerFightSince < 0) runtime->playerFightSince = now;
        if (now - runtime->playerFightSince >= 45 && now >= runtime->playerBypassUntil) {
            runtime->playerBypassUntil = now + 24;
            runtime->playerFightSince = now;
            target = nullptr;
            std::fprintf(stderr, "[PLAYER_BRAIN] wid=%ld event=disengage time=%.2f\n", unit->getWatchID(), now);
        }
    }
    // Wait for stragglers before contact; briefly withdraw an outmatched force.
    const bool separated = enemyThreat > 0 && glm::distance(position, regroup) > 1600;
    const bool regroupNeeded = !squad.extracting && (enemyThreat > ownThreat * 1.5f || separated);
    if (regroupNeeded && now >= runtime->playerRegroupUntil + 20) {
        runtime->playerRegroupUntil = now + 4;
        std::fprintf(stderr, "[PLAYER_BRAIN] wid=%ld event=regroup own=%.1f threat=%.1f time=%.2f\n",
            unit->getWatchID(), ownThreat, enemyThreat, now);
    }
    if (regroupNeeded && now < runtime->playerRegroupUntil) {
        intent.location = glm::distance(position, regroup) > 200 ? regroup : home;
        intent.posture = mc2::player::Posture::Retreat;
        runtime->engageTargetWID = 0;
        return intent;
    }
    // Reissue via a lateral approach after 20 s without closing on the objective.
    bool newRecovery = false;
    // Alternate sides; after two attempts scout another pending marker/last contact.
    if (now - runtime->playerProgressTime >= 20) {
        newRecovery = true;
        runtime->playerProgressTime = now;
        runtime->playerBestDistance = distanceToGoal;
        runtime->playerRecoverUntil = now + 10;
        ++runtime->playerRecoveries;
        runtime->playerBypassUntil = now + 12;
        std::fprintf(stderr, "[PLAYER_BRAIN] wid=%ld event=repath attempt=%u distance=%.1f x=%.1f y=%.1f goal_x=%.1f goal_y=%.1f time=%.2f\n",
            unit->getWatchID(), runtime->playerRecoveries, distanceToGoal,
            position.x, position.y, objective.x, objective.y, now);
    }
    if (now < runtime->playerRecoverUntil) {
        glm::vec3 scout = objective;
        if (runtime->playerRecoveries > 2 && !squad.extracting) {
            unsigned marker = 0;
            for (auto* candidate : Team::home->objectives) {
                if (!candidate->DisplayMarker() || candidate->IsHiddenTrigger()
                    || candidate->ReportedStatus() != OS_UNDETERMINED) continue;
                const glm::vec3 markerPosition{candidate->MarkerX(), candidate->MarkerY(), 0};
                if (glm::distance(markerPosition, objective) < 128) continue;
                if (++marker == (runtime->playerRecoveries - 3) / 2 + 1) {
                    scout = {candidate->MarkerX(), candidate->MarkerY(), 0};
                    break;
                }
            }
            if (scout == objective && runtime->playerLastContact != glm::vec3{}) scout = runtime->playerLastContact;
        }
        const auto direction = scout - position;
        const float length = std::max(1.0f, glm::length(direction));
        const float side = runtime->playerRecoveries % 2 ? 1.0f : -1.0f;
        if (runtime->playerRecoveries > 2 && scout != objective)
            intent.location = position + direction * std::min(1.0f, 1200.0f / length);
        else intent.location = position + direction * std::min(1.0f, 400.0f / length)
            + glm::vec3{-direction.y, direction.x, 0} * (side * 250.0f / length);
        intent.location.x = std::clamp(intent.location.x, Terrain::mapTopLeft3d.x + 128,
            Terrain::mapTopLeft3d.x + Terrain::worldUnitsMapSide - 128);
        if (!newRecovery) intent.location = retainWaypoint(intent.location);
        intent.location.y = std::clamp(intent.location.y, Terrain::mapTopLeft3d.y - Terrain::worldUnitsMapSide + 128,
            Terrain::mapTopLeft3d.y - 128);
        runtime->engageTargetWID = 0;
        return intent;
    }
    if (!target && objectiveTarget) {
        auto* object = ObjectManager->getByWatchID(objectiveTarget);
        if (object && !object->isMover() && object->getExists() && !object->isDestroyed()) target = object;
    }
    // Native pursuit chooses a reachable firing position, including for blocked building cells.
    if (target) {
        intent.goal = mc2::player::Goal::Attack;
        intent.targetWatchId = target->getWatchID();
        intent.posture = mc2::player::Posture::Engage;
        intent.longRange = unit->isGuardTower() || (maxArmor > 0 && armor < maxArmor * 0.65f);
    }
    if (intent.goal == mc2::player::Goal::Move) intent.location = retainWaypoint(intent.location);
    runtime->engageTargetWID = intent.targetWatchId;
    return intent;
}
// BRAIN-ENGAGE-1: tickEngageNearest
//
// Per-tick autonomous threat engagement for Patrol/Guard OPORDs (discussion #19: Patrol/Guard
// "engage threats within radius"). Acquires the nearest live enemy within runtime->engageRadius
// and issues a contract-blessed TACTICAL_ORDER_ATTACK_OBJECT via the intent queue — the same
// path CoreAttack uses, with an auto-selected target instead of a hardcoded WID. Re-emits only
// when the target changes (a persistent target keeps its pursue-attack order). Returns true while
// actively engaging so the caller suppresses patrol advance (fight in place, don't walk off).
// Gate: MC2_BRAIN_ENGAGE (default OFF).
bool tickEngageNearest(MechWarrior* warrior, MechBrainRuntime* runtime, int wid) {
    if (!s_brainEngageGate()) return false;
    if (!warrior || !runtime) return false;
    // Scout observes only — it moves its route and reports contacts but never engages.
    if (runtime->scoutObserveOnly) return false;
    // Armed when the unit has an active combatant OPORD (Patrol walks+engages; Guard/Sentry/Escort
    // hold/move+engage).
    if (!runtime->patrolActive && !runtime->guardHold && !runtime->escortMoving) return false;

    MoverPtr veh = warrior->getVehicle();
    if (!veh || veh->isDisabled()) return false;

    // A sleeping Sentry only engages once a detected enemy has woken it (WakeOnAttack).
    if (runtime->sentryAsleep && !runtime->sentryWoken) {
        std::array<int, MAX_CONTACTS_PER_TEAM> wcl; long wn = veh->getContacts(wcl.data(), (1 | 64), 0);   // getContacts writes every valid contact
        if (wn <= 0) return false;                  // still asleep, nothing detected
        runtime->sentryWoken = true;
        std::fprintf(stderr, "[BRAIN_SENTRY_WAKE] wid=%d\n", wid);
        std::fflush(stderr);
    }

    // Detection = the engine's TEAM CONTACT list: enemies this unit's team has actually detected.
    // getContacts() already incorporates per-unit sensor-tier ranges (basic/intermediate/advanced),
    // team sensor sharing, visual sighting and ECM — the engine's full visibility model. So we
    // engage ONLY enemies the team can genuinely perceive, never enemies the unit has no way of
    // knowing exist. Patrol/scripted movement closes the distance until enemies enter detection;
    // we do NOT preempt that movement except to fight a genuinely-detected threat.
    unsigned long tgtWID = 0;
    long teamContacts = 0;
    float tcNear = -1.0f;
    {
        std::array<int, MAX_CONTACTS_PER_TEAM> cl;
        teamContacts = veh->getContacts(cl.data(), (1 | 64), CONTACT_SORT_DISTANCE);  // ENEMY|NOT_DISABLED, nearest first
        if (teamContacts > 0) {
            GameObjectPtr c0 = ObjectManager->get(cl[0]);                       // contact list holds handles
            if (c0) { tgtWID = c0->getWatchID(); tcNear = veh->distanceFrom(c0->getPosition()); }
        }
    }

    // EngageRadius localization: the team shares the contact (the unit KNOWS the enemy exists),
    // but it only commits to attacking once the threat is within its own EngageRadius — distant
    // units keep patrolling/holding instead of the whole map swarming a single sighting.
    // engageRadius<=0 means "no commitment limit" (engage any detected contact).
    if (tgtWID && runtime->engageRadius > 0.0f && tcNear > runtime->engageRadius)
        tgtWID = 0;

    // RequestHelp (answering side): if an ally summoned us, engage the assigned target regardless
    // of our own EngageRadius — we were called to help. Clear the assignment once it is dead/gone.
    if (runtime->helpTargetWID != 0) {
        GameObjectPtr h = ObjectManager->getByWatchID(runtime->helpTargetWID);
        if (h && !h->isDisabled() && veh->isEnemy(h->getTeam()))
            tgtWID = runtime->helpTargetWID;            // answer the call (overrides EngageRadius)
        else
            runtime->helpTargetWID = 0;                 // target gone; stop helping
    }

    if (tgtWID == 0) {
        // No enemy in range — disengage so patrol/idle resumes next tick.
        if (runtime->engageTargetWID != 0) {
            runtime->engageTargetWID = 0;
            std::fprintf(stderr, "[BRAIN_ENGAGE_CLEAR] wid=%d\n", wid);
            std::fflush(stderr);
        }
        return false;
    }

    // Enemy in range. Issue/refresh the attack order only on target change (pursue-attack
    // persists across ticks for the same target).
    if (tgtWID != runtime->engageTargetWID) {
        runtime->engageTargetWID = tgtWID;
        if (s_intentQueueEnabled()) {
            emitBrainIntent(runtime, wid, TACTICAL_ORDER_ATTACK_OBJECT, static_cast<int>(tgtWID), 0, 0, 0, 0);
            std::fprintf(stderr, "[BRAIN_ENGAGE] target=%lu tick=%u wid=%d\n",
                         tgtWID, getBrainTickIndex(), wid);
            std::fflush(stderr);
            if (!s_brainCommitPhaseEnabled())
                commitBrainIntents(warrior, runtime);
            // RequestHelp (calling side): summon allies within AttackerHelpRadius to this target.
            // Localized reinforcement (carver AttackerHelpRadius=100) — NOT a map-wide swarm. A
            // summoned ally engages the target via its helpTargetWID override; nearby sentries wake.
            if (runtime->swRequestHelp == 1 && runtime->swAttackerHelpRadius > 0.0f) {
                long nm = ObjectManager->getNumMovers();
                int called = 0;
                for (long i = 0; i < nm; ++i) {
                    MoverPtr m = ObjectManager->getMover(i);
                    if (!m || m == veh || m->isDisabled()) continue;
                    if (veh->isEnemy(m->getTeam())) continue;                 // allies only
                    if (veh->distanceFrom(m->getPosition()) > runtime->swAttackerHelpRadius) continue;
                    MechWarriorPtr ally = m->getPilot();
                    if (!ally) continue;
                    MechBrainRuntime* art = ally->getBrainRuntime();
                    if (!art) continue;
                    art->helpTargetWID = tgtWID;
                    if (art->sentryAsleep) art->sentryWoken = true;           // a nearby fight wakes a sentry
                    ++called;
                }
                if (called > 0) {
                    std::fprintf(stderr, "[BRAIN_REQUEST_HELP] wid=%d called=%d radius=%.0f target=%lu\n",
                                 wid, called, runtime->swAttackerHelpRadius, tgtWID);
                    std::fflush(stderr);
                }
            }
        } else {
            std::fprintf(stderr, "[BRAIN_ENGAGE_NO_QUEUE] wid=%d requires the TechBrain policy\n", wid);
            std::fflush(stderr);
        }
    }
    return true;  // actively engaging — caller suppresses patrol advance
}

// ---------------------------------------------------------------------------
// BRAIN-OPORD-MOVE-1: tickOpordMove — non-patrol OPORD movement when NOT engaging.
//
//   Escort      : move toward the escortee unit (follow + defend).
//   ReturnToPost: a Guard/Sentry unit that pursued a threat walks back to its post once clear.
//
// Called from runBrain AFTER tickEngageNearest returns false (no current threat) and only when
// the unit is not patrolling. Emits MOVETO_POINT via the intent queue, throttled so we re-order
// only when meaningfully off-target (avoids per-tick order spam). Returns true if it issued a move.
// Gate: MC2_BRAIN_ENGAGE (shares the OPORD-runtime gate set).
static bool advanceOpordSlot(MechBrainRuntime* runtime, int wid);  // BRAIN-OPORD-PROGRESS-1 (defined below)
bool tickOpordMove(MechWarrior* warrior, MechBrainRuntime* runtime, int wid) {
    if (!s_brainEngageGate()) return false;
    if (!warrior || !runtime) return false;
    MoverPtr veh = warrior->getVehicle();
    if (!veh || veh->isDisabled()) return false;
    if (!s_intentQueueEnabled()) return false;
    // Throttle: only re-evaluate the move every 16 brain ticks.
    if (!runtime->escortMoving && !(runtime->guardHold && runtime->swReturnToPost == 1 && runtime->postSet)) return false;
    if ((runtime->opordMoveTick++ % 16u) != 0u) return false;

    // Escort — follow the escortee (or hand off to the next slot if the escortee is gone).
    if (runtime->escortMoving && runtime->escortTargetWID != 0) {
        GameObjectPtr e = ObjectManager->getByWatchID(runtime->escortTargetWID);
        if (!e || e->isDisabled()) {                 // escortee dead/gone — Escort complete
            runtime->escortMoving = false;
            advanceOpordSlot(runtime, wid);
            return false;
        }
        if (e && !e->isDisabled()) {
            glm::vec3 ep = e->getPosition();
            float d = veh->distanceFrom(ep);
            if (d > 120.0f) {                            // stay within ~120 of the escortee
                emitBrainIntent(runtime, wid, TACTICAL_ORDER_MOVETO_POINT, -1, ep.x, ep.y, ep.z, 0);
                if (!s_brainCommitPhaseEnabled()) commitBrainIntents(warrior, runtime);
                std::fprintf(stderr, "[BRAIN_ESCORT_MOVE] wid=%d to=(%g %g) d=%.0f\n", wid, ep.x, ep.y, d);
                std::fflush(stderr);
                return true;
            }
        }
        return false;
    }

    // ReturnToPost — a guard that wandered (pursuing a now-cleared threat) walks back to its post.
    if (runtime->guardHold && runtime->swReturnToPost == 1 && runtime->postSet) {
        glm::vec3 post; post.x = runtime->postPos[0]; post.y = runtime->postPos[1]; post.z = runtime->postPos[2];
        float d = veh->distanceFrom(post);
        if (d > 100.0f) {                                // returned-to-post tolerance
            emitBrainIntent(runtime, wid, TACTICAL_ORDER_MOVETO_POINT, -1, post.x, post.y, post.z, 0);
            if (!s_brainCommitPhaseEnabled()) commitBrainIntents(warrior, runtime);
            std::fprintf(stderr, "[BRAIN_RETURN_POST] wid=%d d=%.0f\n", wid, d);
            std::fflush(stderr);
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// BRAIN-OPORD-PROGRESS-1: advance Primary -> Secondary -> Tertiary when the active slot completes.
// A finite OPORD (a non-looping Patrol/MoveTo/Withdraw reaching its destination, or an Escort that
// lost its target) hands off to the next slot. The successor's hold/engage behavior is activated by
// TYPE — carver's Secondary is almost always Guard, and secondary/tertiary route waypoints are not
// stored (finite-move successors with their own routes are not a carver pattern). Terminal OPORDs
// (looping Patrol, Guard, Sentry) never reach here. Returns true if it advanced a slot.
static bool advanceOpordSlot(MechBrainRuntime* runtime, int wid) {
    if (runtime) brainStoreEvent(runtime, techscript::unitEventBit(techscript::Event::OnOPORDComplete), runtime->opordCursor);
    if (!runtime || runtime->opordCursor >= 2) return false;
    uint8_t next = runtime->opordType[runtime->opordCursor + 1];
    if (next == 255 || next == 9) return false;          // no further slot / PlayerControlled
    runtime->opordCursor++;
    if (next == 7) { runtime->guardHold = true; runtime->engageRadius = 0.0f; }  // Attack: aggressive
    else           { runtime->guardHold = true; }                                // Guard/Sentry/...: hold+engage
    std::fprintf(stderr, "[BRAIN_OPORD_PROGRESS] wid=%d -> slot=%u type=%u\n",
                 wid, static_cast<unsigned>(runtime->opordCursor), static_cast<unsigned>(next));
    std::fflush(stderr);
    return true;
}

// ---------------------------------------------------------------------------
// BRAIN-OPORD-COREPATROL-1: tickPatrolAdvance
//
// Called every brain tick from warrior.cpp AFTER executeSpecialBody_Apply + commitBrainIntents.
// Gate: MC2_BRAIN_PATROL (default OFF).  No-op when gate OFF or patrolActive==false.
//
// Per-tick arrival poll:
//   Reads warrior->curTacOrder.status(warrior) == TACORDER_SUCCESS.
//   On arrival:
//     - Advance cursor: loop → (index+1)%count; once → index+1 clamped to count-1.
//     - If once and index was already at count-1: set patrolActive=false, emit
//       [BRAIN_PATROL_DONE], stop.
//     - Emit MOVETO_POINT to waypoints[newIndex] via emitBrainIntent (gate ON) or
//       direct setGeneralTacOrder (gate OFF).
//     - Emit [BRAIN_PATROL_ADVANCE] from=<old> to=<new> wid=<W>.
//
// moveToEffectApplied is intentionally NOT touched — patrol manages its own cursor guard.
// Returns true if an advance was performed this tick.
bool tickPatrolAdvance(MechWarrior* warrior, MechBrainRuntime* runtime, int wid) {
    if (!s_brainPatrolGate()) return false;
    if (!warrior || !runtime) return false;
    if (!runtime->patrolActive) return false;
    if (runtime->patrolWaypointCount == 0) return false;

    // PATROL-DRIVE-1: initial kick. A freshly-activated patrol (declarative mission.fit OPORD
    // populate) has no outstanding MOVETO order, so the arrival-poll below would never fire and
    // the unit would sit idle. Drive to the CURRENT waypoint once, then let the arrival-poll
    // advance cursor on every subsequent arrival. (The CorePatrol special begin-path emits
    // waypoint[0] itself and sets patrolStarted=true, so it skips this kick.)
    if (!runtime->patrolStarted) {
        runtime->patrolStarted = true;
        uint8_t idx = runtime->patrolWaypointIndex;
        float kx = runtime->patrolWaypoints[idx][0];
        float ky = runtime->patrolWaypoints[idx][1];
        float kz = runtime->patrolWaypoints[idx][2];
        if (s_intentQueueEnabled()) {
            emitBrainIntent(runtime, wid, TACTICAL_ORDER_MOVETO_POINT, -1, kx, ky, kz, 0);
            std::fprintf(stderr, "[BRAIN_PATROL_KICK] index=%u pos=(%g %g %g) tick=%u wid=%d\n",
                         static_cast<unsigned>(idx), kx, ky, kz, getBrainTickIndex(), wid);
            std::fflush(stderr);
            if (!s_brainCommitPhaseEnabled()) {
                commitBrainIntents(warrior, runtime);
            }
        } else {
            std::fprintf(stderr, "[BRAIN_PATROL_NO_QUEUE] kick index=%u wid=%d: requires the TechBrain policy\n",
                         static_cast<unsigned>(idx), wid);
            std::fflush(stderr);
        }
        return true;
    }

    // Poll arrival via public getCurTacOrder() accessor (curTacOrder is protected).
    TacticalOrder* cur = warrior->getCurTacOrder();
    if (!cur || cur->status(warrior) != TACORDER_SUCCESS) return false;

    uint8_t oldIndex = runtime->patrolWaypointIndex;
    uint8_t count    = runtime->patrolWaypointCount;

    // once-mode stop check: already at last waypoint.
    if (!runtime->patrolLoop && oldIndex >= (count - 1)) {
        runtime->patrolActive = false;
        std::fprintf(stderr, "[BRAIN_PATROL_DONE] wid=%d\n", wid);
        std::fflush(stderr);
        advanceOpordSlot(runtime, wid);   // BRAIN-OPORD-PROGRESS-1: hand off to the next OPORD slot
        return false;
    }

    // Advance cursor.
    uint8_t newIndex;
    if (runtime->patrolLoop) {
        newIndex = static_cast<uint8_t>(((oldIndex + 1) % count));
    } else {
        newIndex = static_cast<uint8_t>((oldIndex + 1));
        if (newIndex >= count) {
            newIndex = count - 1;
            runtime->patrolActive = false;
        }
    }
    runtime->patrolWaypointIndex = newIndex;

    std::fprintf(stderr, "[BRAIN_PATROL_ADVANCE] from=%u to=%u wid=%d\n",
                 static_cast<unsigned>(oldIndex), static_cast<unsigned>(newIndex), wid);
    std::fflush(stderr);

    if (!runtime->patrolActive) {
        // once-mode: just advanced to last, now done.
        std::fprintf(stderr, "[BRAIN_PATROL_DONE] wid=%d\n", wid);
        std::fflush(stderr);
        advanceOpordSlot(runtime, wid);   // BRAIN-OPORD-PROGRESS-1: hand off to the next OPORD slot
        return true;
    }

    float wx = runtime->patrolWaypoints[newIndex][0];
    float wy = runtime->patrolWaypoints[newIndex][1];
    float wz = runtime->patrolWaypoints[newIndex][2];

    // Emit MOVETO_POINT to new waypoint.
    // Emit MOVETO_POINT via intent queue only.
    // (No direct setGeneralTacOrder here — relaxed_guard_doc call-site count must stay 6.)
    // Live usage requires the TechBrain policy; without it a NO_QUEUE trace fires.
    if (s_intentQueueEnabled()) {
        emitBrainIntent(runtime, wid, TACTICAL_ORDER_MOVETO_POINT, -1, wx, wy, wz, 0);
        std::fprintf(stderr, "[BRAIN_PATROL_EMIT] index=%u pos=(%g %g %g) tick=%u wid=%d\n",
                     static_cast<unsigned>(newIndex), wx, wy, wz, getBrainTickIndex(), wid);
        std::fflush(stderr);
        // GAP B: tickPatrolAdvance runs outside the normal apply+commit block, so with
        // commit-phase OFF it must self-commit inline. With commit-phase ON, leave the
        // intent in pendingIntents so the deferred WID-ordered drain (objmgr.cpp) picks
        // it up — self-committing here would drain pendingIntentCount→0 and the deferred
        // phase would report committed=0.
        if (!s_brainCommitPhaseEnabled()) {
            commitBrainIntents(warrior, runtime);
        }
    } else {
        std::fprintf(stderr, "[BRAIN_PATROL_NO_QUEUE] advance index=%u wid=%d: requires the TechBrain policy\n",
                     static_cast<unsigned>(newIndex), wid);
        std::fflush(stderr);
    }
    return true;
}

// ---------------------------------------------------------------------------
// DISPATCH-LOADER-RAW-1: parseBrainSpecialBody_RawScan
//
// Raw line-scanner for the new brace-block TechSpecial format used by
// carver_v_enhanced (and any other tool that emits inline-quoted DO args).
//
// Format parsed:
//   TechSpecial {
//       key  = "..."
//       alias = "..."
//       type = "..."
//       sourceABLFunction = "..."
//       Body {
//           DO <rest-of-line>
//           STOP
//       }
//   }
//
// Multiple TechSpecial blocks are parsed; ALL verbs from ALL bodies are
// appended to outBody.verbs in file order.
//
// Safety caps (DISPATCH-LOADER-RAW-1):
//   kMaxLineLen     = 512 bytes — a longer order line or field value is skipped with a message; its braces still count.
//   kMaxVerbsPerBody = 256 — excess lines within one Special are skipped with a message.
//   kMaxBodies      = 256 — excess TechSpecial blocks are skipped entirely.
//
// FORBIDDEN-CALL CONTRACT:
//   Calls ONLY std::ifstream + string ops + fprintf/fflush. No order functions.
//   No warrior pointer. No tac-order writes. Verified by inspection.
//
// Returns true if at least one verb was loaded.
static const int kMaxLineLen      = 512;
static const int kMaxVerbsPerBody = 256;
static const int kMaxBodies       = 256;

// parseBrainSpecialBody_RawScan
//
// TECHSCRIPT-CALL-CHAIN-1A: extended to also populate outIndex (if non-null).
// For each TechSpecial block, the key= field is captured into a SpecialIndexEntry
// alongside the block's Body verbs. This is unconditional (not gated) — the index
// is always populated when the raw scanner runs, regardless of DISPATCH_CALL state.
// The gate controls runtime call resolution only.
//
// Entry-body selection rule (for outBody — the existing single-body member):
//   1. First TechSpecial block whose key contains "scenario_main" (case-sensitive).
//   2. Else first block whose type field = "MissionSpecial".
//   3. Else the first block found.
// If no blocks are found, outBody remains empty.
//
// Helper: parse a quoted string value from "key = \"...\""  or  "key = [...]".
// Returns the value token or "" on failure.
static std::string parseQuotedField(mc2::czstring p) {
    while (*p == ' ' || *p == '\t') ++p;
    char closeDelim = '\0';
    if (*p == '"')      closeDelim = '"';
    else if (*p == '[') closeDelim = ']';
    else                return "";
    ++p;
    const char* end = std::strchr(p, closeDelim);
    if (!end) return "";
    return std::string(p, end);
}

static int chooseUnitEntry(const SpecialIndex& index, size_t own, const std::vector<char>& owned);

// 2 a key with "scenario_main", 1 type "MissionSpecial", else 0: the rank by which the units pick their body.
static int entryRank(const SpecialIndexEntry& e) {
    return e.key.find("scenario_main") != std::string::npos ? 2 : e.type == "MissionSpecial" ? 1 : 0;
}

// The Specials of a strict file that the mission runner owns: its roots (eventRoot) and every Special they reach through TechSpecial.Call or
// inheritance, found the way execution finds them (specialIndexFind, so an alias or another case counts, and an exact key wins), in the resolved
// index (so a global helper or an inherited body is followed too). `keep` (-1 none) is never reached: the entry the file declares.
static std::vector<char> walkEventOwned(const SpecialIndex& index, int keep) {
    std::vector<char> owned(index.size(), 0);
    std::vector<size_t> todo;
    for (size_t i = 0; i < index.size(); ++i)
        if (index[i].eventRoot) { owned[i] = 1; todo.push_back(i); }
    while (!todo.empty()) {
        const SpecialIndexEntry& from = index[todo.back()];
        todo.pop_back();
        auto reach = [&](const std::string& name) {
            const SpecialIndexEntry* target = specialIndexFind(index, name);
            if (!target) return;
            const size_t at = static_cast<size_t>(target - index.data());
            if (!owned[at] && static_cast<int>(at) != keep) { owned[at] = 1; todo.push_back(at); }
        };
        for (const std::string& callee : from.body.called) reach(callee);
        for (const std::string& parent : from.inheritedFrom) reach(parent);   // the parent whose body a handler inherited
    }
    return owned;
}

// A Special that only a handler reaches is the runner's. Only when no entry the file declares is left unreached (its scenario_main or
// MissionSpecial is inherited or called by a handler) does the one the units would take stay theirs.
static std::vector<char> eventOwnedEntries(const SpecialIndex& index, size_t own) {
    std::vector<char> owned = walkEventOwned(index, -1);
    const int left = chooseUnitEntry(index, own, owned);
    if (left >= 0 && entryRank(index[static_cast<size_t>(left)]) > 0) return owned;
    std::vector<char> rootsOnly(index.size(), 0), nonRoots(index.size(), 0);
    for (size_t i = 0; i < index.size(); ++i) { rootsOnly[i] = index[i].eventRoot; nonRoots[i] = !index[i].eventRoot; }
    const int declared = chooseUnitEntry(index, own, rootsOnly);
    if (declared < 0 || entryRank(index[static_cast<size_t>(declared)]) == 0) return owned;
    // A root of the same or a higher rank is the file's declared entry already: what it reaches is the runner's, whatever its key says.
    const int rootEntry = chooseUnitEntry(index, own, nonRoots);
    if (rootEntry >= 0 && entryRank(index[static_cast<size_t>(rootEntry)]) >= entryRank(index[static_cast<size_t>(declared)])) return owned;
    return walkEventOwned(index, declared);
}

// The unit's own body is the first of the highest rank among the first `own` entries (the mission's, not the global library's): a key with
// "scenario_main", else type "MissionSpecial", else the first one. A refused entry Special is not replaced by another: nothing runs.
// -1 when the runner owns every one of them.
static int chooseUnitEntry(const SpecialIndex& index, size_t own, const std::vector<char>& owned) {
    int chosen = -1, chosenRank = -1;
    for (size_t i = 0; i < own && i < index.size(); ++i) {
        if (i < owned.size() && owned[i]) continue;
        if (index[i].type == "UnitBrainSpecial") continue;   // only a unit bound to it runs it, never the shared body
        const int rank = entryRank(index[i]);
        if (rank > chosenRank) { chosen = static_cast<int>(i); chosenRank = rank; }
    }
    return chosen;
}

static bool parseBrainSpecialBody_RawScan(mc2::czstring fitPath, BrainSpecialBody& outBody,
                                           SpecialIndex* outIndex,
                                           std::string* outChosenKey = nullptr, bool compile = true,
                                           std::vector<techscript::TriggerDecl>* outTriggers = nullptr) {
    std::ifstream inFile = mc2::platform::OpenDataStream(fitPath);
    if (!inFile.is_open())
        return false;

    const std::string fileName(fitPath);
    const bool strict = techScriptFileIsStrict(fileName);
    int lineNo = 0;
    int droppedLines = 0;            // lenient files: Body lines that were not understood
    int firstDroppedLine = 0;

    // One state for a whole Special. Refused is final: refuse() is its only writer, nothing leaves it, and the
    // index build below gives a refused Special no orders, however many Bodies it has.
    enum class SpecialState { Open, Committed, Refused };
    struct RawSpecial {
        std::string key;
        std::string type;
        std::string alias;        // BRAINSPECIAL-ALIAS-1
        std::string variantOf;    // BRAINSPECIAL-VARIANTOF-1
        SpecialState state = SpecialState::Open;
        int refusedLines = 0;
        std::vector<BrainSpecialBody> bodies;
    };
    std::vector<RawSpecial> specials;   // the last one is the one being read
    BrainSpecialBody reading;           // its orders so far; a second Body goes on after the first
    const auto refuse = [&](RawSpecial& sp) { if (strict) sp.state = SpecialState::Refused; };
    const auto refuseLine = [&](const std::string& reason) {
        techScriptMessage(fileName, lineNo, reason, specials.back().key);
        ++specials.back().refusedLines;
        refuse(specials.back());
    };

    // The blocks that are open around the cursor. Inner: a brace pair inside a Body. Skipped: a nested named block
    // (flags { }, Meta { }, ...), known by its structure and not by its name.
    enum class Block { Special, Body, Inner, Aliases, Skipped, Trigger };
    std::vector<Block> open;
    // `Trigger { }` blocks at file top level; checked against the Specials once the whole file is read.
    struct RawTrigger { techscript::TriggerDecl decl; std::string eventName; std::string unitText; bool bad = false; };
    std::vector<RawTrigger> triggers;

    const auto finishSpecial = [&](const char* unclosed) {
        RawSpecial& sp = specials.back();
        if (unclosed) {
            techScriptMessage(fileName, lineNo, unclosed, sp.key);
            refuse(sp);
        }
        if (sp.key.empty() && sp.alias.empty()) {
            techScriptMessage(fileName, lineNo, "Special has neither a key nor an alias");
            refuse(sp);
        }
        for (size_t i = 0; !sp.key.empty() && i + 1 < specials.size(); ++i) {
            if (specials[i].key != sp.key) continue;
            techScriptMessage(fileName, lineNo, strict ? "a second Special with this key: neither runs"
                                                       : "a second Special with this key; the first one wins", sp.key);
            refuse(specials[i]);   // an ambiguous key must not run either Special
            refuse(sp);
            break;
        }
        if (strict && sp.refusedLines > 0)
            techScriptMessage(fileName, lineNo, std::to_string(sp.refusedLines) + " line(s) not understood: the Special does not run", sp.key);
        if (sp.state == SpecialState::Open) sp.state = SpecialState::Committed;
        // A Special without a Body still has one (empty) index entry; a lenient file drops it when it is unclosed.
        if (sp.bodies.empty() && (strict || !unclosed)) sp.bodies.emplace_back();
        reading = {};
        open.clear();
    };
    const auto pushBody = [&] { specials.back().bodies.push_back(reading); };
    const auto closeBlock = [&] {
        if (open.empty()) return;      // the brace of a block that is not ours
        const Block closed = open.back();
        open.pop_back();
        if (closed == Block::Body) pushBody();
        else if (closed == Block::Special) finishSpecial(nullptr);
    };
    // One `name = value` of a Trigger block. The values are numbers, so unlike a Special's fields they are not quoted.
    const auto triggerField = [&](const std::string& name, const std::string& value) {
        RawTrigger& t = triggers.back();
        const auto number = [&](int& slot) {
            char* end = nullptr;
            const long v = std::strtol(value.c_str(), &end, 10);
            if (value.empty() || *end != '\0' || v < 0 || v > 1000000) {
                techScriptMessage(fileName, lineNo, name + " needs a whole number, not \"" + value + "\"");
                t.bad = true;
            } else {
                slot = static_cast<int>(v);
            }
        };
        const auto real = [&](float& slot) {
            char* end = nullptr;
            const float v = std::strtof(value.c_str(), &end);
            if (value.empty() || *end != '\0' || !std::isfinite(v) || v < 0.0f) {
                techScriptMessage(fileName, lineNo, name + " needs a number of 0 or more, not \"" + value + "\"");
                t.bad = true;
            } else {
                slot = v;
            }
        };
        if (name == "event") t.eventName = value;
        else if (name == "run") t.decl.run = value;
        else if (name == "unit") t.unitText = value;
        else if (name == "area") number(t.decl.area);
        else if (name == "objective") number(t.decl.objective);
        else if (name == "timer") number(t.decl.timer);
        else if (name == "threshold") real(t.decl.threshold);
        else if (name == "cooldown") real(t.decl.cooldown);
        else {
            techScriptMessage(fileName, lineNo, "Trigger has no field " + name);
            t.bad = true;
        }
    };
    // The load checks of every Trigger (known event, existing Special key, unit in range); a bad one is dropped, the rest load.
    const auto checkTriggers = [&] {
        for (RawTrigger& t : triggers) {
            const auto say = [&](const std::string& reason) { techScriptMessage(fileName, t.decl.line, reason); t.bad = true; };
            if (techscript::eventRefused(t.eventName)) say("event " + t.eventName + " is not available in this engine");
            else if (!techscript::eventFromName(t.eventName, t.decl.event)) say("unknown event \"" + t.eventName + "\"");
            if (t.decl.run.empty()) say("Trigger has no run = \"<key>\"");
            else if (std::none_of(specials.begin(), specials.end(), [&](const RawSpecial& s) { return s.key == t.decl.run; }))
                say("Trigger runs \"" + t.decl.run + "\", and the file has no Special with that key");
            if (!t.unitText.empty()) {
                const std::string_view prefix = "Warrior";
                char* end = nullptr;
                const long n = t.unitText.compare(0, prefix.size(), prefix) == 0 ? std::strtol(t.unitText.c_str() + prefix.size(), &end, 10) : -1;
                if (n < 1 || n >= MAX_WARRIORS || !end || *end != '\0') say("unit \"" + t.unitText + "\" is not a Warrior1 to Warrior" + std::to_string(MAX_WARRIORS - 1));
                else t.decl.unit = static_cast<int>(n);
            }
            if (!t.bad && outTriggers) outTriggers->push_back(t.decl);
        }
    };
    // False: the file has too many Specials, the rest is not read.
    const auto openBlock = [&](const std::string& header) {
        if (!open.empty() && header == "TechSpecial") {   // never inside another block: a missing brace must not swallow it
            if (open.front() == Block::Special)
                finishSpecial("the next TechSpecial starts inside this Special (a closing brace is missing)");
            open.clear();
        }
        if (!open.empty()) {
            open.push_back(open.back() == Block::Special && header == "Body" ? Block::Body : Block::Skipped);
        } else if (header == "TechSpecial") {
            if (static_cast<int>(specials.size()) >= kMaxBodies) {
                techScriptMessage(fileName, lineNo, "more than " + std::to_string(kMaxBodies) + " Specials in one file; the rest is skipped");
                return false;
            }
            specials.emplace_back();
            open.push_back(Block::Special);
        } else if (header == "Trigger") {
            triggers.emplace_back();
            triggers.back().decl.file = fileName;
            triggers.back().decl.line = lineNo;
            open.push_back(Block::Trigger);
        } else if (header == "Aliases") {
            open.push_back(Block::Aliases);
        } else if (header == "Body") {
            techScriptMessage(fileName, lineNo, "Body is outside a TechSpecial block; it is not read");
        }
        return true;
    };
    // True: a field that this reader keeps.
    const auto field = [&](const std::string& name, const std::string& value) {
        if (open.empty()) return false;
        if (open.back() == Block::Aliases) {
            // BRAINSPECIAL-ALIAS-1: top-level Aliases { <alias> = "<canonical>" } block.
            if (name.empty() || name.size() >= 64 || value.empty()) return true;
            aliasRegistryAdd(name.c_str(), value.c_str());
            if (s_brainAliasGate()) {
                std::fprintf(stderr, "[BRAIN_ALIAS_REG] alias=%s canonical=%s\n", name.c_str(), value.c_str());
                std::fflush(stderr);
            }
            return true;
        }
        if (open.back() != Block::Special) return false;
        RawSpecial& sp = specials.back();
        std::string* slot = name == "key" ? &sp.key : name == "type" ? &sp.type : name == "alias" ? &sp.alias
                          : name == "variantOf" ? &sp.variantOf : nullptr;
        if (slot && static_cast<int>(value.size()) > kMaxLineLen)
            refuseLine("line too long (" + std::to_string(value.size()) + " bytes), skipped");
        else if (slot)
            *slot = value;
        return slot != nullptr;
    };
    // One line of a Body: DO <order>, STOP, WAIT, WAIT_UNTIL (the last three with the flow gate). Never dropped silently.
    const auto statement = [&](const std::string& text) {
        if (static_cast<int>(text.size()) > kMaxLineLen) {
            refuseLine("line too long (" + std::to_string(text.size()) + " bytes), skipped");
            std::string head = text.substr(0, 5);
            for (char& c : head) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            if (head.compare(0, 2, "IF") == 0 || head.compare(0, 4, "ELSE") == 0 || head.compare(0, 5, "ENDIF") == 0 || head.compare(0, 3, "LET") == 0)
                specials.back().state = SpecialState::Refused;   // a dropped control line would join its branch to the one before
            return;
        }
        const size_t wl = std::min(text.find_first_of(" \t;"), text.size());
        const std::string word = text.substr(0, wl);
        const bool semicolon = wl < text.size() && text[wl] == ';';
        std::string verb;
        std::string why;   // what is wrong with a control word after DO
        if (word == "STOP") verb = word;
        else if ((word == "WAIT" || word == "WAIT_UNTIL") && !semicolon) verb = text;
        else if (word == "DO" && !semicolon) {
            verb = text.substr(std::min(text.find_first_not_of(" \t", wl), text.size()));
            // a control word after DO is no order and no control line: the run and the block check would read it differently
            std::string first = verb.substr(0, verb.find_first_of(" \t"));
            for (char& c : first) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            if (first == "if" || first == "else" || first == "elseif" || first == "endif" || first == "let") {
                why = "write " + first + " as a line of its own, without DO";
                verb.clear();
            }
        }
        else if (word == "IF" || word == "ELSEIF" || word == "LET" || ((word == "ELSE" || word == "ENDIF") && text.find('{') == std::string::npos))
            verb = text;   // compileBrainBody reads it
        verb.resize(verb.find_last_not_of(" \t;") + 1);
        if (verb.empty()) {
            // a line that reads as IF / ELSE / ENDIF / LET in any case or form is never dropped: its branch would join the one before it
            std::string lower = word;
            for (char& c : lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            // (a line with a brace, `} ELSE {` of some other block, is not one of ours)
            const bool controlLike = text.find('{') == std::string::npos && (!why.empty() || lower == "if" || lower == "else" || lower == "elseif" || lower == "endif" || lower == "let");
            if (strict || controlLike) {
                refuseLine(why.empty() ? "unknown line" : why);
                if (controlLike) specials.back().state = SpecialState::Refused;   // also in a lenient file
            } else if (droppedLines++ == 0) {
                firstDroppedLine = lineNo;
            }
        } else if (word != "DO" && !s_brainFlowGate()) {
            return;
        } else if (static_cast<int>(reading.verbs.size()) >= kMaxVerbsPerBody) {
            refuseLine("more than " + std::to_string(kMaxVerbsPerBody) + " lines in one Body; the rest is skipped");
        } else {
            reading.verbs.push_back(std::move(verb));
            reading.where.push_back({fileName, lineNo});
        }
    };

    const auto trimmed = [](std::string_view t) {
        const size_t first = t.find_first_not_of(" \t\r");
        return first == std::string_view::npos ? std::string() : std::string(t.substr(first, t.find_last_not_of(" \t\r") + 1 - first));
    };
    // Past one character, or past a whole quoted text (an unclosed one ends with the line). `brackets`: [text] is a
    // quoted text too, up to its first ']', as in parseQuotedField and the readers of the order arguments.
    const auto past = [](const char* t, bool brackets) {
        if (const char* close = brackets && *t == '[' ? std::strchr(t, ']') : nullptr) return close + 1;
        if (*t++ != '"') return t;
        while (*t && *t != '"') t += *t == '\\' && t[1] ? 2 : 1;
        return *t ? t + 1 : t;
    };

    // One cursor over the text. Each branch moves it only past what the branch has read, so the rest of a line is
    // always read next, in whatever block is open by then.
    std::string line;
    std::string text;       // outside a Body: what stands since the last value, brace or line start
    std::string header;     // the name for the next '{': `text`, or that of an earlier line when '{' stands alone
    bool full = false;
    while (!full && std::getline(inFile, line)) {
        ++lineNo;
        for (const char* p = line.c_str(); *p && *p != ';' && !full;) {
            if (!open.empty() && (open.back() == Block::Body || open.back() == Block::Inner)) {
                p += std::strspn(p, " \t\r");
                if (*p == '}') { closeBlock(); ++p; continue; }
                if (std::strncmp(p, "TechSpecial", 11) == 0 && p[11 + std::strspn(p + 11, " \t")] == '{') {
                    pushBody();
                    finishSpecial("the next TechSpecial starts inside this Special (a closing brace is missing)");
                    continue;
                }
                // A statement ends with the line or at the brace that closes the block around it.
                int inner = 0;
                const char* end = p;
                for (; *end && *end != ';' && (*end != '}' || inner > 0); end = past(end, true))
                    inner += (*end == '{') - (*end == '}');
                if (*end == ';') end += std::strlen(end);
                if (const std::string t = trimmed({p, static_cast<size_t>(end - p)}); !t.empty() && t[0] != ';') statement(t);
                open.insert(open.end(), static_cast<size_t>(inner), Block::Inner);
                p = end;
            } else if (*p == '{') {
                if (const std::string t = trimmed(text); !t.empty()) header = t;
                full = !openBlock(header);
                text.clear();
                header.clear();
                ++p;
            } else if (*p == '}') {
                closeBlock();
                text.clear();
                header.clear();
                ++p;
            } else if (*p == '=') {
                ++p;
                p += std::strspn(p, " \t");
                if (*p == '{') continue;   // `flags = {`: a block too
                if (!open.empty() && open.back() == Block::Trigger) {
                    const std::string value = *p == '"' || *p == '[' ? parseQuotedField(p) : std::string(p, p + std::strcspn(p, " \t\r;{}\""));
                    triggerField(trimmed(text), value);
                    text.clear();
                    header.clear();
                    p = *p == '"' || *p == '[' ? past(p, true) : p + std::strcspn(p, " \t\r;{}\"");
                    continue;
                }
                const bool ours = field(trimmed(text), parseQuotedField(p));
                text.clear();
                header.clear();
                // A list of a field that is not ours may hold blocks and quoted texts: read on inside it.
                if (*p == '"' || *p == '[') p = past(p, ours || p[std::strcspn(p, "]{}\"")] == ']');
                else p += std::strcspn(p, " \t;{}\"");
            } else {
                const char* next = past(p, false);
                text.append(p, next);
                p = next;
            }
        }
        if (const std::string t = trimmed(text); !t.empty()) header = t;
        text.clear();
    }
    if (!open.empty() && open.front() == Block::Special)
        finishSpecial("the file ends inside a Special (a closing brace is missing)");
    checkTriggers();

    if (droppedLines > 0) {
        techScriptMessage(fileName, firstDroppedLine,
                          droppedLines == 1 ? std::string("1 line was not understood")
                                            : std::to_string(droppedLines) + " lines were not understood");
    }

    // The one place where orders leave the reader: one index entry per Body, none of them with orders when the
    // Special was refused.
    SpecialIndex blocks;
    for (const RawSpecial& sp : specials) {
        // A strict file's Special is one executable body: its Body blocks run in file order as one. A lenient file keeps one entry per Body.
        std::vector<BrainSpecialBody> merged;
        if (strict && sp.bodies.size() > 1) {
            merged.emplace_back();
            for (const BrainSpecialBody& b : sp.bodies) {
                merged.back().verbs.insert(merged.back().verbs.end(), b.verbs.begin(), b.verbs.end());
                merged.back().where.insert(merged.back().where.end(), b.where.begin(), b.where.end());
            }
        }
        for (const BrainSpecialBody& body : merged.empty() ? sp.bodies : merged) {
            SpecialIndexEntry entry;
            entry.special   = static_cast<int>(&sp - specials.data());
            entry.key       = sp.key;
            entry.alias     = sp.alias;       // BRAINSPECIAL-ALIAS-1
            entry.variantOf = sp.variantOf;   // BRAINSPECIAL-VARIANTOF-1
            entry.type      = sp.type;
            entry.refused   = sp.state == SpecialState::Refused;
            if (!entry.refused) entry.body = body;
            entry.body.loaded = !entry.body.verbs.empty();
            blocks.push_back(std::move(entry));
        }
    }
    if (blocks.empty())
        return false;

    // A strict file's MissionSpecials and the Specials its Triggers run belong to the mission runner (a refused Trigger's too), never to a unit
    // as its own body. Found as execution finds them; settleUnitBody looks again once the global library and the inheritance are in the index.
    for (SpecialIndexEntry& e : blocks)
        e.eventRoot = strict && e.type == "MissionSpecial";
    for (const RawTrigger& t : triggers)
        if (strict && !t.decl.run.empty())
            if (const SpecialIndexEntry* root = specialIndexFind(blocks, t.decl.run)) blocks[static_cast<size_t>(root - blocks.data())].eventRoot = true;

    if (compile) compileSpecials(blocks);   // the whole file is read, so every alias is known
    // Every Special of a strict file may belong to the mission runner: the units get no body then.
    const int chosen = chooseUnitEntry(blocks, blocks.size(), strict ? eventOwnedEntries(blocks, blocks.size()) : std::vector<char>{});
    if (chosen >= 0) outBody = blocks[chosen].body;

    // BRAINSPECIAL-VARIANTOF-1: report the chosen entry key so the caller can re-sync
    // outBody after variantOf inheritance resolves (the chosen block may be an
    // empty-body variant whose verbs only exist post-resolution).
    if (outChosenKey)
        *outChosenKey = chosen < 0 || blocks[chosen].refused ? std::string() : blocks[chosen].key;
    if (outIndex)
        *outIndex = std::move(blocks);
    return true;
}

// ---------------------------------------------------------------------------
// parseBrainSpecialBody_FitIni
//
// Legacy FitIniFile-based loader.  Retained as fallback for bracket-form fixtures
// ([BrainSpecial] / [Body] / DO0=...) that don't use the brace-block TechSpecial format.
// This is the original parseBrainSpecialBody implementation, renamed.
//
// FORBIDDEN-CALL CONTRACT: calls FitIniFile API only. No order functions.
static bool parseBrainSpecialBody_FitIni(mc2::czstring fitPath, BrainSpecialBody& outBody) {
    FitIniFile fit;

    if (fit.open(fitPath) != NO_ERR) {
        fit.close();
        return false;
    }

    if (fit.seekBlock("BrainSpecial") != NO_ERR) {
        fit.close();
        return false;
    }

    if (fit.seekBlock("Body") != NO_ERR) {
        fit.close();
        return false;
    }

    char keyBuf[16];
    // UNITQUERY-SETTARGETPRIORITY-1: 64→256. Symbolic verbs (e.g. UnitQuery.SetTargetpriority
    // with a '+'-joined CONTACT_CRITERIA_* expression) exceed 63 chars and were silently
    // truncated. The RawScan/brace-block path uses std::string (no cap); only this legacy
    // FitIni reader had the fixed buffer.
    char verbBuf[256];
    for (int i = 0; i < kMaxVerbsPerBody; ++i) {
        (*std::format_to_n(keyBuf, (sizeof(keyBuf)) - 1, "DO{:d}", mc2::fmt::as_i32(i)).out = '\0');
        verbBuf[0] = '\0';
        long result = fit.readIdString(keyBuf, verbBuf, static_cast<unsigned long>((sizeof(verbBuf) - 1)));
        if (result != NO_ERR)
            break;
        if (verbBuf[0] != '\0')
            outBody.verbs.push_back(std::string(verbBuf));
    }

    fit.close();
    return !outBody.verbs.empty() && compileBrainBody(outBody, {});
}

// ---------------------------------------------------------------------------
// BRAINSPECIAL-SCOPE-GLOBAL-1 — GlobalSpecial scope (gate MC2_BRAIN_SCOPE_GLOBAL).
//
// Spec (discussion #18): four Special scopes; GlobalSpecial = reusable mod/game
// scripts. Engine adaptation: a `global_specials.fit` file in the same directory
// as the mission specials file is parsed at mission load and its TechSpecial
// blocks are merged into the mission's special index as a shared LIBRARY:
//   - global blocks are TechSpecial.Call targets (and, later, variantOf parents);
//   - they NEVER provide a mission's root/entry body;
//   - mission-local keys win on collision ([BRAIN_SCOPE_GLOBAL_SHADOWED]);
//   - global Aliases{} blocks register FIRST, so mission aliases override them.
// Gate OFF (default): no global parse, no merge — byte-identical.
//
// FORBIDDEN-CALL CONTRACT: file scan + string ops + fprintf only. No order functions.
static bool s_brainScopeGlobalGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

// Derive "<dir-of-missionFitPath>/global_specials.fit" and raw-scan it into gIndex.
// Returns true if the file existed and contained at least one TechSpecial block.
// No-op (false) when the gate is OFF.
static bool parseGlobalSpecials(mc2::czstring missionFitPath, SpecialIndex& gIndex) {
    if (!s_brainScopeGlobalGate()) return false;
    char gpath[256];
    const char* lastSlash = nullptr;
    for (const char* c = missionFitPath; *c; ++c)
        if (*c == '/' || *c == '\\') lastSlash = c;
    if (lastSlash) {
        size_t dirLen = static_cast<size_t>((lastSlash - missionFitPath)) + 1;
        if (dirLen >= sizeof(gpath) - 24) return false;
        std::memcpy(gpath, missionFitPath, dirLen);
        (*std::format_to_n(gpath + dirLen, (sizeof(gpath) - dirLen) - 1, "global_specials.fit").out = '\0');
    } else {
        (*std::format_to_n(gpath, (sizeof(gpath)) - 1, "global_specials.fit").out = '\0');
    }
    BrainSpecialBody gBody;   // discarded — globals never provide the entry body
    if (!parseBrainSpecialBody_RawScan(gpath, gBody, &gIndex, nullptr, false))   // appendGlobalSpecials has them compiled: a mission alias counts for them too
        return false;
    std::fprintf(stderr, "[BRAIN_SCOPE_GLOBAL] parsed %d global special block(s) from %s\n",
                 static_cast<int>(gIndex.size()), gpath);
    std::fflush(stderr);
    return !gIndex.empty();
}

// ---------------------------------------------------------------------------
// BRAINSPECIAL-VARIANTOF-1 — variantOf inheritance (gate MC2_BRAIN_VARIANTOF).
//
// Spec (discussion #18): "A variantOf Special inherits the full body of its parent
// and can override specific behavior by re-declaring sections." Engine adaptation
// (SPEC-DELTA, documented in .claude/TECHSCRIPT-GAP-CLOSURE-1.md #14):
//   - child with EMPTY Body inherits the parent chain's verbs wholesale;
//   - child that re-declares a Body overrides it entirely (engine blocks have
//     exactly one overridable section — Body — so override granularity = whole Body);
//   - resolution runs AFTER the global merge, so a mission variant can inherit a
//     GlobalSpecial parent ("protected core Specials": extend without overwriting);
//   - parent chain depth <= 8, cycle-guarded (mirrors the Call-chain guards).
// Gate OFF (default): variantOf fields are parsed but ignored — byte-identical.
//
// FORBIDDEN-CALL CONTRACT: index walk + string copies + fprintf only. No order functions.
static bool s_brainVariantOfGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)

static void resolveVariantInheritance(SpecialIndex* index) {
    if (!index || !s_brainVariantOfGate()) return;
    static constexpr int kVariantMaxDepth = 8;
    for (SpecialIndexEntry& e : *index) {
        if (e.variantOf.empty() || e.refused) continue;   // a refused Special never inherits a body
        if (!e.body.verbs.empty()) {
            std::fprintf(stderr, "[BRAIN_VARIANTOF_OVERRIDE] child=%s parent=%s (body re-declared)\n",
                         e.key.c_str(), e.variantOf.c_str());
            std::fflush(stderr);
            continue;
        }
        // Walk the parent chain until a body-bearing ancestor (or guard trip).
        std::vector<std::string> visited;
        visited.push_back(e.key);
        std::string parentKey = e.variantOf;
        const SpecialIndexEntry* src = nullptr;
        bool cycle = false, unknown = false;
        int depth = 0;
        while (depth < kVariantMaxDepth) {
            const SpecialIndexEntry* p = specialIndexFind(*index, parentKey);
            if (!p) { unknown = true; break; }
            for (const std::string& v : visited) {
                if (v == p->key) { cycle = true; break; }
            }
            if (cycle) break;
            visited.push_back(p->key);
            if (!p->body.verbs.empty() || p->variantOf.empty() || p->refused) { src = p; break; }   // a refused link ends the chain empty
            parentKey = p->variantOf;
            ++depth;
        }
        if (unknown) {
            std::fprintf(stderr, "[BRAIN_VARIANTOF_UNKNOWN] child=%s parent=%s (not in index)\n",
                         e.key.c_str(), parentKey.c_str());
            std::fflush(stderr);
        } else if (cycle) {
            std::fprintf(stderr, "[BRAIN_VARIANTOF_CYCLE] child=%s parent=%s (chain cycles; left as-authored)\n",
                         e.key.c_str(), parentKey.c_str());
            std::fflush(stderr);
        } else if (depth >= kVariantMaxDepth) {
            std::fprintf(stderr, "[BRAIN_VARIANTOF_DEPTH] child=%s depth=%d max=%d (left as-authored)\n",
                         e.key.c_str(), depth, kVariantMaxDepth);
            std::fflush(stderr);
        } else if (src && !src->body.verbs.empty()) {
            e.body = src->body;   // same-vector element copy: no push, no realloc
            e.inheritedFrom.assign(visited.begin() + 1, visited.end());
            std::fprintf(stderr, "[BRAIN_VARIANTOF] child=%s parent=%s inherited=%d verb(s)\n",
                         e.key.c_str(), src->key.c_str(), static_cast<int>(src->body.verbs.size()));
            std::fflush(stderr);
        } else {
            std::fprintf(stderr, "[BRAIN_VARIANTOF_EMPTY] child=%s parent=%s (parent chain has no body)\n",
                         e.key.c_str(), e.variantOf.c_str());
            std::fflush(stderr);
        }
    }
}

// Re-sync the entry body after variantOf resolution: the chosen block may have been an
// empty-body variant. Fill outBody from the (now-resolved) chosen index entry.
// Gate-guarded no-op; only fills an EMPTY outBody (override bodies are already correct).
static void resyncEntryBodyAfterVariants(BrainSpecialBody& outBody, const SpecialIndex* index,
                                          std::string_view chosenKey) {
    if (!index || chosenKey.empty() || !s_brainVariantOfGate()) return;
    if (!outBody.verbs.empty()) return;
    const SpecialIndexEntry* ce = specialIndexFind(*index, chosenKey);
    if (ce && !ce->body.verbs.empty()) {
        outBody = ce->body;
        std::fprintf(stderr, "[BRAIN_VARIANTOF] entry body %.*s resolved to %d verb(s)\n",
                     static_cast<int>(chosenKey.size()), chosenKey.data(), static_cast<int>(outBody.verbs.size()));
        std::fflush(stderr);
    }
}

// Append non-colliding global entries into the mission index (mission-local wins).
static void appendGlobalSpecials(SpecialIndex* outIndex, SpecialIndex& gIndex) {
    if (!outIndex || gIndex.empty()) return;
    int merged = 0, shadowed = 0;
    compileSpecials(gIndex);   // before a second Body of the same key is passed over
    for (SpecialIndexEntry& ge : gIndex) {
        if (ge.key.empty()) continue;
        if (specialIndexFind(*outIndex, ge.key)) {
            std::fprintf(stderr, "[BRAIN_SCOPE_GLOBAL_SHADOWED] key=%s (mission-local wins)\n",
                         ge.key.c_str());
            std::fflush(stderr);
            ++shadowed;
            continue;
        }
        outIndex->push_back(std::move(ge));
        ++merged;
    }
    std::fprintf(stderr, "[BRAIN_SCOPE_GLOBAL] merged=%d shadowed=%d (index=%d blocks)\n",
                 merged, shadowed, static_cast<int>(outIndex->size()));
    std::fflush(stderr);
}

// Once the global library is merged: resolve the inheritance, then settle the unit's own body. In a strict file the runner's Specials and
// their helpers are known only now (a handler may inherit its calls, or call a global Special that calls a local helper), so the body is chosen
// again here; in a lenient file it is the entry the reader chose, filled in from its parent when it inherits.
static void settleUnitBody(bool strict, size_t ownEntries, BrainSpecialBody& outBody, SpecialIndex* outIndex, std::string_view chosenKey) {
    resolveVariantInheritance(outIndex);
    if (strict && outIndex && ownEntries > 0) {   // no entries: the legacy form gave the body
        bool bound = false;   // a strict file with a UnitBrainSpecial: a unit that is not bound to one runs nothing
        for (size_t i = 0; i < ownEntries && i < outIndex->size(); ++i) bound = bound || (*outIndex)[i].type == "UnitBrainSpecial";
        if (bound) { outBody = BrainSpecialBody{}; return; }
        const int chosen = chooseUnitEntry(*outIndex, ownEntries, eventOwnedEntries(*outIndex, ownEntries));
        outBody = chosen < 0 ? BrainSpecialBody{} : (*outIndex)[static_cast<size_t>(chosen)].body;
        return;
    }
    resyncEntryBodyAfterVariants(outBody, outIndex, chosenKey);
}

// ---------------------------------------------------------------------------
// parseBrainSpecialBody — public entry point (DISPATCH-LOADER-RAW-1)
//
// Strategy:
//   1. Try raw brace-block scanner first (handles inline-quoted DO args).
//   2. If no TechSpecial blocks found (raw scanner returned empty), fall back
//      to the legacy FitIniFile-based [BrainSpecial]/[Body]/DO0= form.
//   Both forms emit the same [BRAIN_DISPATCH] trace on success.
//   BRAINSPECIAL-SCOPE-GLOBAL-1: when MC2_BRAIN_SCOPE_GLOBAL=1, global_specials.fit
//   (same directory) is parsed FIRST (alias precedence: mission overrides global)
//   and its blocks are appended to the index AFTER the mission parse succeeds.
//
// Caller passes missionName like "mc2_01" (no path prefix, no extension).
// Returns true if at least one verb was loaded.
bool parseBrainSpecialBody(mc2::czstring missionName, BrainSpecialBody& outBody,
                            SpecialIndex* outIndex, std::vector<techscript::TriggerDecl>* outTriggers) {
    outBody = {};
    techScriptMessagesClear();

    // BRAINSPECIAL-ALIAS-1: reset the alias registry to its built-in seeds before
    // each specials parse (mission-ephemeral, like the special cache).
    aliasRegistrySeed();

    char fitPath[256];
    (*std::format_to_n(fitPath, (sizeof(fitPath)) - 1, "data/missions/{}_specials.fit", mc2::fmt::safe(missionName)).out = '\0');

    // BRAINSPECIAL-SCOPE-GLOBAL-1: parse the global library first (gate-guarded no-op).
    SpecialIndex gIndex;
    bool haveGlobal = parseGlobalSpecials(fitPath, gIndex);

    // Try raw brace-block scanner first.
    // CALL-CHAIN-1A: outIndex forwarded (may be nullptr if caller doesn't need it).
    std::string chosenKey;  // BRAINSPECIAL-VARIANTOF-1: entry-body key for post-resolve re-sync
    bool ok = parseBrainSpecialBody_RawScan(fitPath, outBody, outIndex, &chosenKey, true, outTriggers);

    if (!ok) {
        // No TechSpecial brace blocks found — try legacy bracket-form fallback.
        // NOTE: legacy FitIni form does NOT populate the index (no TechSpecial blocks).
        std::fprintf(stderr, "[BRAIN_DISPATCH_RAW] no TechSpecial blocks in %s — trying FitIni fallback\n",
                     fitPath);
        std::fflush(stderr);
        ok = parseBrainSpecialBody_FitIni(fitPath, outBody);
        if (ok) {
            std::fprintf(stderr, "[BRAIN_DISPATCH_RAW] FitIni fallback loaded %s: %d verbs\n",
                         fitPath, static_cast<int>(outBody.verbs.size()));
            std::fflush(stderr);
        }
    }

    // BRAINSPECIAL-SCOPE-GLOBAL-1: merge global library blocks (mission-local wins).
    // Only when the mission itself loaded — globals never provide the entry body.
    const size_t ownEntries = outIndex ? outIndex->size() : 0;   // the library's entries come after them
    if (ok && haveGlobal)
        appendGlobalSpecials(outIndex, gIndex);

    // BRAINSPECIAL-VARIANTOF-1: resolve inheritance AFTER the global merge (a mission
    // variant may inherit a GlobalSpecial parent), then re-sync the entry body.
    if (ok)
        settleUnitBody(techScriptFileIsStrict(fitPath), ownEntries, outBody, outIndex, chosenKey);

    if (ok) {
        outBody.loaded = true;
        std::fprintf(stderr, "[BRAIN_DISPATCH] parsed %s_specials.fit: %d verbs (index=%d blocks)\n",
                     missionName, static_cast<int>(outBody.verbs.size()),
                     outIndex ? static_cast<int>(outIndex->size()) : 0);
        std::fflush(stderr);
    }
    return outBody.loaded;
}

// ---------------------------------------------------------------------------
// GAP-A MULTI-WARRIOR SPECIALS: mission-level specials cache.
//
// The _specials.fit body is mission-level — identical for every warrior. At mission
// load (mission.cpp), only warriors whose brainRuntime is already allocated (named in
// _ai.fit) get their specialBody parsed. Warriors whose brainRuntime is allocated
// LAZILY inside runBrain (warrior.cpp) miss that parse window, so their specialBody
// stays loaded=false and they never dispatch. This cache parses the file ONCE at
// mission load and lets lazily-allocated runtimes copy the parsed body in.
//
// Lifecycle: mission-ephemeral. Reset + populated once per mission load when
// MC2_BRAIN_DISPATCH=1. Copy is by value — BrainSpecialBody and SpecialIndex are pure
// value types (no internal pointers), so the per-runtime copy is self-contained.
static BrainSpecialBody g_missionSpecialBody;
static SpecialIndex     g_missionSpecialIndex;
static bool             g_missionSpecialCached = false;
static std::vector<techscript::TriggerDecl> g_missionTriggers;
static bool             g_missionSpecialsStrict = false;

const SpecialIndex& missionSpecialIndex() { return g_missionSpecialIndex; }
const std::vector<techscript::TriggerDecl>& missionTriggers() { return g_missionTriggers; }
bool missionSpecialsStrict() { return g_missionSpecialsStrict; }

void resetMissionSpecialCache() {
    g_missionSpecialBody = BrainSpecialBody();
    g_missionSpecialIndex.clear();
    g_missionTriggers.clear();
    g_missionSpecialsStrict = false;
    g_missionSpecialCached = false;
    techscript::missionRunnerStop();
}

void cacheMissionSpecialBody(mc2::czstring specialFitName) {
    resetMissionSpecialCache();
    if (parseBrainSpecialBody(specialFitName, g_missionSpecialBody, &g_missionSpecialIndex, &g_missionTriggers)) {
        g_missionSpecialCached = g_missionSpecialBody.loaded;
        g_missionSpecialsStrict = techScriptFileIsStrict("data/missions/" + std::string(specialFitName) + "_specials.fit");
        techscript::missionRunnerStart();
    }
}

// A save load: the cache and the runner of the mission before it end here, whatever the save holds. The save's own mission is parsed again
// when the policy runs Specials; a mission without any leaves no runner.
void reloadMissionSpecialsForLoad(bool techBrain, mc2::czstring specialFitName) {
    if (techBrain) cacheMissionSpecialBody(specialFitName);
    else resetMissionSpecialCache();
}

// The same cache from an explicit path, so a test reads a fixture file the way the mission load reads its own.
void cacheMissionSpecialBodyFromPath(mc2::czstring fitPath) {
    resetMissionSpecialCache();
    if (parseBrainSpecialBodyFromPath(fitPath, g_missionSpecialBody, &g_missionSpecialIndex, &g_missionTriggers)) {
        g_missionSpecialCached = g_missionSpecialBody.loaded;
        g_missionSpecialsStrict = techScriptFileIsStrict(fitPath);
        techscript::missionRunnerStart();
    }
}

// A unit bound to a Special (unit variable "__special": the number of its entry in the mission's index, -1 for a binding that was refused)
// runs that Special and no other; a refused binding runs nothing. Returns true when the unit's body changed.
static bool applyUnitBinding(MechBrainRuntime* rt, const VarEntry& bound) {
    const SpecialIndex& idx = g_missionSpecialIndex;
    const long at = std::strtol(bound.value, nullptr, 10);
    const bool ok = at >= 0 && static_cast<size_t>(at) < idx.size() && !idx[static_cast<size_t>(at)].refused &&
                    idx[static_cast<size_t>(at)].type == "UnitBrainSpecial";
    if (!ok) {
        if (rt->specialBody.loaded && rt->specialBody.verbs.empty()) return false;   // already runs nothing
        techScriptMessage("specials", 0, "a unit is bound to a Special that is not there, is refused or is not a UnitBrainSpecial; the unit runs nothing");
        rt->specialBody = BrainSpecialBody{};
        rt->specialBody.loaded = true;
        return true;
    }
    const BrainSpecialBody& want = idx[static_cast<size_t>(at)].body;
    if (rt->specialBody.loaded && rt->specialBody.lines == want.lines) return false;
    rt->specialBody = want;
    rt->specialBody.loaded = true;
    rt->specialIndex = idx;
    return true;
}

bool bindUnitToSpecial(MechBrainRuntime* rt, std::string_view key) {
    if (!rt) return false;
    const SpecialIndexEntry* e = specialIndexFind(g_missionSpecialIndex, key);
    const bool ok = e && !e->refused && e->type == "UnitBrainSpecial";
    if (!ok)
        techScriptMessage("specials", 0, "bind: the Special \"" + std::string(key) + "\" is not there, is refused or is not a UnitBrainSpecial; the unit runs nothing");
    const std::string at = ok ? std::to_string(e - g_missionSpecialIndex.data()) : std::string("-1");
    if (!rt->varStore.set(kSpecialBindingVar, at.c_str(), VarScope::Unit)) {
        techScriptMessage("specials", 0, "bind: the unit's variable store is full; the unit is not bound");
        return false;
    }
    // A new Special starts from its first line: what the old one marked as given does not count for it.
    rt->waitStateCount = 0;
    rt->flowFiredCount = 0;
    for (int i = 0; i < rt->varStore.count; ++i)
        if (std::strncmp(rt->varStore.entries[i].key, kBridgeMarkerPrefix, sizeof(kBridgeMarkerPrefix) - 1) == 0)
            std::strcpy(rt->varStore.entries[i].value, "0");
    rt->specialBody = BrainSpecialBody{};
    rt->specialBody.loaded = !ok;   // a refused binding is an empty body that is loaded: the unit runs nothing
    applyUnitBinding(rt, *rt->varStore.find(kSpecialBindingVar, VarScope::Unit));
    return ok;
}

bool applyCachedSpecialBodyToRuntime(MechBrainRuntime* rt) {
    if (!rt) return false;
    if (!g_missionSpecialCached) return false;
    if (const VarEntry* bound = rt->varStore.find(kSpecialBindingVar, VarScope::Unit)) return applyUnitBinding(rt, *bound);   // also when a body is loaded
    if (rt->specialBody.loaded) return false;  // already parsed its own copy at load
    rt->specialBody  = g_missionSpecialBody;
    rt->specialIndex = g_missionSpecialIndex;
    std::fprintf(stderr, "[BRAIN_DISPATCH] GAP-A: applied cached specials to lazily-alloc'd runtime\n");
    std::fflush(stderr);
    return true;
}

// ---------------------------------------------------------------------------
// BRAIN-DISPATCH-HARNESS-1: parseBrainSpecialBodyFromPath
//
// Explicit-path variant of parseBrainSpecialBody for offline harness use.
// Directly opens fitPath without the "data/missions/<name>_specials.fit" construction.
// Same scanner logic (raw brace-block first, FitIni fallback).
bool parseBrainSpecialBodyFromPath(mc2::czstring fitPath, BrainSpecialBody& outBody,
                                    SpecialIndex* outIndex, std::vector<techscript::TriggerDecl>* outTriggers) {
    outBody = {};
    techScriptMessagesClear();

    // BRAINSPECIAL-ALIAS-1: reset the alias registry to its built-in seeds (harness path).
    aliasRegistrySeed();

    // BRAINSPECIAL-SCOPE-GLOBAL-1: parse the global library first (gate-guarded no-op).
    SpecialIndex gIndex;
    bool haveGlobal = parseGlobalSpecials(fitPath, gIndex);

    std::string chosenKey;  // BRAINSPECIAL-VARIANTOF-1
    bool ok = parseBrainSpecialBody_RawScan(fitPath, outBody, outIndex, &chosenKey, true, outTriggers);
    if (!ok) {
        std::fprintf(stderr, "[BRAIN_DISPATCH_RAW] no TechSpecial blocks in %s — trying FitIni fallback\n", fitPath);
        std::fflush(stderr);
        ok = parseBrainSpecialBody_FitIni(fitPath, outBody);
        if (ok) {
            std::fprintf(stderr, "[BRAIN_DISPATCH_RAW] FitIni fallback loaded %s: %d verbs\n",
                         fitPath, static_cast<int>(outBody.verbs.size()));
            std::fflush(stderr);
        }
    }
    const size_t ownEntries = outIndex ? outIndex->size() : 0;   // the library's entries come after them
    if (ok && haveGlobal)
        appendGlobalSpecials(outIndex, gIndex);
    // BRAINSPECIAL-VARIANTOF-1: resolve inheritance after global merge; re-sync entry body.
    if (ok)
        settleUnitBody(techScriptFileIsStrict(fitPath), ownEntries, outBody, outIndex, chosenKey);
    if (ok) {
        outBody.loaded = true;
        std::fprintf(stderr, "[BRAIN_DISPATCH] parsed %s: %d verbs (index=%d blocks)\n",
                     fitPath, static_cast<int>(outBody.verbs.size()),
                     outIndex ? static_cast<int>(outIndex->size()) : 0);
        std::fflush(stderr);
    }
    return outBody.loaded;
}

// ---------------------------------------------------------------------------
// Gate init helper for DISPATCH_VAR (used by both execute functions).
static bool s_dispatchVarGate() { return mc2::brainpolicy::techBrain(); }   // BrainExecutionPolicy (was a gate)
