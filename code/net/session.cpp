#include "session.h"
#include "turn_crypto.h"
#include "lobby_client.h"
#include "relay_path.h"
#include "sim_code_identity.h"
#include "Gates/gate_cold.h"
#include "Gates/gate_row.h"
#include "../../mclib/vfs.h"
#include "Platform/Network.hpp"
#include "Platform/Process.hpp"
#include "Platform/NativeFile.hpp"
#include "Platform/Dialog.hpp"
#include <filesystem>
#include <fstream>
#include <enet/enet.h>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <algorithm>
#include <iterator>
#include <mutex>
#include <condition_variable>
#include <system_error>
#include <thread>
#include <utility>
#include <random>
#include <chrono>

namespace mc2::net {
namespace {
enum class Wire : std::uint8_t { Hello = 1, Sync, Timing, Loaded, Application, Secret, Signed };
enum class Kind : std::uint8_t { Request, Challenge, Proof, Accepted, Data, Ping, Pong, Leave, Receipt, Desync, Close, Room };
using Nonce = std::array<std::uint8_t, 16>;
struct Stamp {
    std::uint32_t version{}, role{}, generation{};
    Nonce guest{}, host{};
    std::uint64_t sequence{};
    std::uint8_t kind{};
    void fields(save::Archive& a) { a(version, role, generation, guest, host, sequence, kind); }
};
struct Channel {
    save::Digest secret{};
    Stamp id{};
    std::uint64_t tx = 0, rx = 0;
    save::Bytes sign(Kind kind, std::span<const std::uint8_t> data = {}) {
        Stamp stamp = id;
        stamp.kind = static_cast<std::uint8_t>(kind);
        if (kind >= Kind::Data) stamp.sequence = ++tx;
        save::Archive a;
        stamp.fields(a);
        auto bytes = a.bytes();
        bytes.insert(bytes.end(), data.begin(), data.end());
        const auto mac = turncrypto::hmacSha1(secret, bytes);
        bytes.insert(bytes.end(), mac.begin(), mac.end());
        return bytes;
    }
    bool verify(std::span<const std::uint8_t>& bytes, Stamp& stamp) const {
        constexpr auto n = turncrypto::Mac{}.size();
        if (bytes.size() < n || !turncrypto::equal(bytes.last(n), turncrypto::hmacSha1(secret, bytes.first(bytes.size() - n)))) return false;
        bytes = bytes.first(bytes.size() - n);
        save::Archive a(bytes);
        stamp.fields(a);
        if (!a.good() || stamp.version != id.version || stamp.role != (id.role ^ 1u)) return false;
        bytes = bytes.last(a.remaining());
        return true;
    }
    bool matches(const Stamp& stamp) const {
        return stamp.generation == id.generation && stamp.guest == id.guest && stamp.host == id.host;
    }
    bool accept(const Stamp& stamp) {
        if (!matches(stamp) || stamp.sequence != rx + 1) return false;
        ++rx;
        return true;
    }
};
struct Outage {
    std::uint32_t since{}, heard{}, ping{}, pong{}, started{};
    unsigned attempt{};
    bool active{}, expired{}, atResult{};
    void lost(std::uint32_t now) {
        if (!active) since = now;
        active = true;
        started = now;
    }
    unsigned left(std::uint32_t now) const {
        return !active || now - since >= 60000 ? 0 : 60 - (now - since) / 1000;
    }
    bool freshPong(std::uint32_t now, std::uint32_t when) const {
        // Compare ages because the millisecond clock wraps.
        return now - when < 4000 && now - when < now - pong;
    }
    bool silent(std::uint32_t now) const { return now - heard >= 4000; }
};
}
std::vector<std::string> lanAddresses() { return platform::LocalIpv4Addresses(); }
std::string allInterfacesEndpoint(std::string_view endpoint) {
    const auto colon = endpoint.rfind(':');
    const auto port = colon == endpoint.npos ? std::string_view{} : endpoint.substr(colon + 1);
    const bool numeric = !port.empty() && port.size() <= 5 && std::ranges::all_of(port, [](char c) { return c >= '0' && c <= '9'; });
    return "0.0.0.0:" + (numeric ? std::string(port) : std::string("23460"));
}
namespace {
constexpr std::uint32_t magic = 0x314e324d; // M2N1, little endian fields
constexpr std::uint32_t loadedMagic = 0x44414f4c; // LOAD, reserved transport control
void fields(save::Archive& a, Identity& id) {
    a(id.executable, id.content);
    std::vector<std::uint8_t> name(id.mission.begin(), id.mission.end());
    a.sequence(name, 128);
    if (a.reading()) id.mission.assign(name.begin(), name.end());
    auto& caps = id.capabilities;
    a(caps.minRules, caps.maxRules, caps.maxPlayers, caps.transfers, caps.rosters, caps.target);
    a(id.roster, id.seed, id.syncData, id.difficulty, id.unlimitedAmmo, id.cpuPhongRetire, id.realLos, id.aoeStyle,
      id.cameraView, id.cameraFov, id.destructionEffects);
    a.sequence(id.components, 256, [](save::Archive& archive, Identity::Component& component) {
        std::vector<std::uint8_t> name(component.name.begin(), component.name.end());
        archive.sequence(name, 128);
        if (archive.reading()) component.name.assign(name.begin(), name.end());
        archive(component.digest);
    });
    // Display text only: the name is cleaned again on receipt (24 characters, caught control and broken UTF-8 bytes dropped).
    std::vector<std::uint8_t> playerName(id.playerName.begin(), id.playerName.end());
    a.sequence(playerName, 96);
    if (a.reading()) id.playerName = lobbyCleanText(std::string(playerName.begin(), playerName.end()), 24);
    std::vector<std::uint8_t> packs(id.packs.begin(), id.packs.end());   // display text too: cleaned again on receipt
    a.sequence(packs, 400);
    if (a.reading()) id.packs = cleanPacks(std::string(packs.begin(), packs.end()));
    a(id.dataKb);
}
}
std::string cleanPacks(std::string_view text) {
    std::string result;
    unsigned entries = 0;
    for (std::size_t begin = 0; begin < text.size() && entries < 16;) {
        auto end = text.find(';', begin);
        if (end == text.npos) end = text.size();
        const auto entry = text.substr(begin, end - begin);
        begin = end + 1;
        const bool plain = !entry.empty() && entry.size() <= 64 && std::ranges::all_of(entry, [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '-' || c == '=';
        });
        if (!plain || result.size() + entry.size() + 1 > 400) continue;   // a spoiled entry is dropped, not repaired
        result += std::string(entry) + ';';
        ++entries;
    }
    return result;
}
std::string packsDifference(std::string_view own, std::string_view other) {
    const auto parse = [](std::string_view list) {
        std::map<std::string, std::string> packs;
        for (std::size_t begin = 0; begin < list.size();) {
            auto end = list.find(';', begin);
            if (end == list.npos) end = list.size();
            const auto entry = list.substr(begin, end - begin);
            const auto eq = entry.find('=');
            packs[std::string(entry.substr(0, eq))] = eq == entry.npos ? std::string() : std::string(entry.substr(eq + 1));
            begin = end + 1;
        }
        return packs;
    };
    const auto mine = parse(own), theirs = parse(other);
    std::string missingHere, missingThere, differs;
    const auto add = [](std::string& list, const std::string& name) {
        if (list.size() < 60) list += (list.empty() ? "" : ", ") + name;
        else if (!list.ends_with("...")) list += ", ...";
    };
    for (const auto& [name, version] : theirs) {
        const auto found = mine.find(name);
        if (found == mine.end()) add(missingHere, name);
        else if (found->second != version) add(differs, name);
    }
    for (const auto& [name, version] : mine) if (!theirs.contains(name)) add(missingThere, name);
    std::string text;
    if (!missingHere.empty()) text += " You do not have: " + missingHere + ".";
    if (!missingThere.empty()) text += " The other player does not have: " + missingThere + ".";
    if (!differs.empty()) text += " A different version on each PC: " + differs + ".";
    return text.empty() ? text : "The two players use other mods." + text;
}
std::string digestText(const save::Digest& digest) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    return result;
}
namespace {
bool plainOwner(std::string_view owner) {
    return !owner.empty() && owner.size() <= 64 && std::ranges::all_of(owner, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '-';
    });
}
}
std::string modComponentName(std::string_view owner) {
    if (plainOwner(owner)) return std::string(modComponentPrefix) + std::string(owner);
    const auto digest = save::sha256(save::Bytes(owner.begin(), owner.end()));
    return std::string(modComponentPrefix) + '#' + digestText(digest).substr(0, 16);
}
namespace {
// The owner is named only from a name that passes plainOwner again here: the peer's text is never shown as sent.
std::string modVersionText(std::string_view component) {
    const auto owner = component.substr(modComponentPrefix.size());
    if (plainOwner(owner)) return "Both players need the same version of mod " + std::string(owner) + ".";
    return "Both players need the same version of every mod.";
}
std::string modMismatch(const Identity& local, const Identity& remote) {
    const auto isMod = [](const Identity::Component& c) { return c.name.starts_with(modComponentPrefix); };
    for (const auto& component : local.components) {
        if (!isMod(component)) continue;
        const auto peer = std::ranges::find(remote.components, component.name, &Identity::Component::name);
        if (peer == remote.components.end() || peer->digest != component.digest) return modVersionText(component.name);
    }
    for (const auto& component : remote.components) {
        if (!isMod(component)) continue;
        if (std::ranges::find(local.components, component.name, &Identity::Component::name) == local.components.end())
            return modVersionText(component.name);
    }
    return {};
}
constexpr std::string_view modVersionStart = "Both players need the same version of ";
constexpr std::string_view effectsMismatch = "The two players have different vehicle destruction effects. Use the same effect mods on both PCs.";
constexpr std::string_view syncMismatch = "simulation data sync capability mismatch";
// The hello selects the highest common rules number. This engine can run exactly one, so a range alone must never imply
// emulation of older rules. Order of the checks = order of the words a player reads: system, rules, then what the match needs.
std::string negotiate(const Identity& local, Identity& remote) {
    const auto& a = local.capabilities;
    auto& b = remote.capabilities;
    const auto first = (std::max)(a.minRules, b.minRules);
    const auto last = (std::min)(a.maxRules, b.maxRules);
    if (a.target != b.target)
        return "The two players use different systems (Windows, Linux or Mac), which cannot play together yet.";
    if (!a.minRules || !b.minRules || first > last || last != simulationRules)
        return "The two players have game versions with different simulation rules (this PC: " + std::to_string(a.maxRules) +
            ", other PC: " + std::to_string(b.maxRules) + "). Install the newest version on both PCs.";
    if ((std::min)(a.maxPlayers, b.maxPlayers) < 2)
        return "The two players need support for a two-player match.";
    if (local.syncData != remote.syncData) return std::string(syncMismatch);

    // The lobby must also verify the mounted files at the mission hello.
    // A direct join uses the manifest's own final digest instead.
    const auto shared = a.transfers & b.transfers;
    const bool verify = !local.syncData || local.mission == "lobby";
    if (local.syncData && !(shared & Capabilities::manifest))
        return "The two players need support for transferring mission files.";
    if (verify && !(shared & Capabilities::installed))
        return "The two players need support for checking installed mission files.";
    if (local.roster != remote.roster || local.roster > maxRosterTarget)
        return "The two players need the same starting unit count, up to 16.";
    const auto roster = local.roster ? Capabilities::topUp : Capabilities::authored;
    if (!(a.rosters & b.rosters & roster))
        return local.roster ? "The two players need support for adding extra starting units."
                            : "The two players need support for the mission's original starting units.";
    b = {last, last, 2, (local.syncData ? Capabilities::manifest : 0u) | (verify ? Capabilities::installed : 0u), roster, a.target};
    return {};
}
// Fixed words only: a host never shows text that a visitor sent.
std::string refusalText(std::string_view mismatch, bool hosting) {
    std::string text(mismatch);
    if (mismatch.starts_with("content SHA-256 mismatch") || mismatch.starts_with(syncMismatch))
        // The same actionable notice fits both peers without the generic host prefix.
        return "The two players have different game files, so install the same mods and imported games on both PCs.";
    else if (mismatch.starts_with("malformed handshake") || mismatch == "handshake size")
        text = "The other game sent an invalid multiplayer setup.";
    else if (hosting && !mismatch.starts_with("The two players ") && !mismatch.starts_with(modVersionStart))
        text = "The two games do not match.";
    return hosting ? "A player tried to join. " + text : text;
}
}
std::string versionsDiffer(std::uint32_t own, std::uint32_t other) {
    // A game from before the rules numbers (0.2.5 and older) plays only with its own build: the cure is its update, not ours.
    if (own >= firstRulesVersion && other >= firstVersionCode && other < firstRulesVersion)
        return "The two players have different versions of the game: the other player's is 0.2.5 or older and must be updated.";
    return "The two players have different versions of the game (this PC: " + std::to_string(own) + ", other PC: " +
        std::to_string(other) + "). Install the newest version on both PCs.";
}
std::string playerDisplayName(std::string_view name, bool host) {
    const std::string clean = lobbyCleanText(name, 24);
    return clean.empty() ? std::string(host ? "Host" : "Player 2") : clean;
}
save::Bytes hello(const Identity& identity, std::uint32_t version) {
    save::Archive a;
    auto id = identity;
    id.playerName = lobbyCleanText(identity.playerName, 24);
    id.packs = cleanPacks(identity.packs);
    auto tag = magic;
    a(tag, version);
    fields(a, id);
    if (!a.good() || id.mission.empty()) throw std::runtime_error("invalid MP identity");
    return a.bytes();
}
bool validMatchSettings(std::uint32_t difficulty, std::uint32_t unlimitedAmmo) {
    return difficulty <= maxDifficulty && unlimitedAmmo <= 1;
}
// Text from the other side, for the log and the trace: printable ASCII only.
std::string printable(std::string text) {
    for (auto& c : text) if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e) c = '?';
    return text;
}
std::string checkHello(std::span<const std::uint8_t> packet, const Identity& local, Identity* accepted, std::uint32_t ownVersion) {
    if (packet.size() > 48 * 1024) return "handshake size";
    save::Archive a(packet);
    Identity remote;
    std::uint32_t tag = 0, version = 0;
    a(tag, version);
    if (!a.good() || tag != magic) return "malformed handshake";
    if (version != ownVersion) return versionsDiffer(ownVersion, version);
    fields(a, remote);
    if (!a.finish() || remote.mission.empty()) return "malformed handshake";
    if (!local.validCamera() || !validMatchSettings(local.difficulty, local.unlimitedAmmo))
        return "This game's own match settings are not valid for multiplayer.";
    if (!remote.validCamera() || !validMatchSettings(remote.difficulty, remote.unlimitedAmmo))
        return "malformed handshake (match settings)";
    if (remote.mission != local.mission) return "The two players chose different missions.";
    if (remote.seed != local.seed) return "The two players need the same mission seed.";
    if (auto reason = negotiate(local, remote); !reason.empty()) return reason;
    // Before any transfer and whatever the sync mode: mod files never travel, so the two PCs must already hold the same ones.
    if (auto reason = modMismatch(local, remote); !reason.empty()) return reason;
    if (remote.executable != local.executable)
        return "The two players have different simulation settings. Use the same mods and start options on both PCs.";
    // Definitions and clones are installed locally before the data transfer.
    if (remote.destructionEffects != local.destructionEffects) return std::string(effectsMismatch);
    if (!local.syncData && remote.content != local.content) {
        std::string reason = "content SHA-256 mismatch";
        for (const auto& component : local.components) {
            const auto peer = std::ranges::find(remote.components, component.name, &Identity::Component::name);
            if (peer == remote.components.end() || peer->digest != component.digest)
                reason += "\n" + component.name + " local=" + digestText(component.digest) +
                    " peer=" + (peer == remote.components.end() ? "missing" : digestText(peer->digest));
        }
        for (const auto& component : remote.components)
            if (std::ranges::find(local.components, component.name, &Identity::Component::name) == local.components.end())
                reason += "\n" + printable(component.name) + " local=missing peer=" + digestText(component.digest);
        return reason;
    }
    if (accepted) *accepted = std::move(remote);
    return {};
}
std::uint32_t delayForRtt(std::uint32_t rtt, std::uint32_t jitter) {
    const auto budget = static_cast<std::uint64_t>(rtt) + 2ull * jitter;
    return static_cast<std::uint32_t>(std::clamp<std::uint64_t>((budget * 30 + 999) / 1000 + 2, 3, 12));
}
namespace {
// Directory + extension rows of the synced simulation data; the name itself is not judged here.
bool simDataRow(std::string_view path) {
    // Geometry and clips supply simulation sockets and clocks. Sync their sources;
    // textures remain cosmetic (embedded textures travel with an imported model).
    // a sim-affecting mod is identified by its effective bytes rather than its label.
    struct Row { std::string_view directory, extensions; };
    static constexpr Row rows[] = {
        {"data/missions/", "|fit|csv|abl|abi|abx|pak|"},
        {"data/objects/", "|fit|csv|pak|"},
        {"data/terrain/", "|fit|pak|"},
        {"data/defs/rules/", "|fit|json|"},
        {"data/defs/units/", "|fit|json|"},
        {"data/defs/chassis/", "|fit|"},
        {"data/defs/weapons/", "|fit|json|"},
        {"data/defs/armor/", "|fit|json|"},
        {"data/defs/equipment/", "|fit|csv|json|"},
        {"data/tgl/", "|ini|tgl|agl|ase|glb|fbx|bin|json|"},
        {"data/anim_overrides/", "|json|ase|agl|"},
    };
    const auto dot = path.rfind('.');
    if (dot == path.npos) return false;
    const auto extension = "|" + std::string(path.substr(dot + 1)) + "|";
    for (const auto& row : rows)
        if (path.starts_with(row.directory) && row.extensions.find(extension) != row.extensions.npos) return true;
    return false;
}
}
bool simDataPath(std::string_view path) {
    if (path.size() > 512 || path.find("..") != path.npos || path.find_first_of("\\:") != path.npos) return false;
    // Stock content is lowercase ASCII (VFS keys are lowercased by NormalizeKey before they reach this check), plus the
    // ordinary space that stock and mod file names use ("gray death dropship.ini"). Anything else aliases: bytes >= 0x80 and "~"
    // (8.3 short names, superscript device names such as com\xb9) can reach a file the cache already verified under another name.
    if (!std::ranges::all_of(path, [](unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '/' || c == '-' || c == ' '; })) return false;
    // Every component must name one ordinary file or directory on every platform: no empty or "." parts, no trailing
    // dot or space (Windows drops them, aliasing another name) and no Windows device names (a file called con.csv opens the console).
    for (std::size_t begin = 0; begin <= path.size();) {
        auto end = path.find('/', begin);
        if (end == path.npos) end = path.size();
        const auto part = path.substr(begin, end - begin);
        if (part.empty() || part == "." || part.size() > 255 || part.back() == '.' || part.back() == ' ') return false;
        auto stem = part.substr(0, part.find('.'));
        while (!stem.empty() && stem.back() == ' ') stem.remove_suffix(1);
        if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") return false;
        if (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '1' && stem[3] <= '9') return false;
        begin = end + 1;
    }
    return simDataRow(path);
}
std::string unsafeSimNamesError(const std::vector<std::string>& keys) {
    std::string names;
    std::size_t count = 0;
    for (const auto& key : keys) {
        // No backslash fold: the keys are VFS keys, which fst_normalize_loose_key already turned into '/', so a backslash key cannot arrive.
        std::string folded = key;
        for (auto& c : folded) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        // Windows drops trailing dots and spaces, so "a.fit." still names a synced file.
        while (!folded.empty() && (folded.back() == '.' || folded.back() == ' ')) folded.pop_back();
        if (!simDataRow(folded) || simDataPath(key)) continue;
        if (count++ < 8) names += "\n  " + key;
    }
    if (!count) return {};
    if (count > 8) names += "\n  ... and " + std::to_string(count - 8) + " more";
    return "simulation data names cannot be synced safely (rename or remove them; not silently skipped):" + names;
}
bool localSimAsset(std::string_view path) {
    return path.starts_with("data/tgl/") || path.starts_with("data/anim_overrides/");
}
std::string_view simSourceHash() { return MC2_SIM_CODE_HASH; }
namespace {
// One simulation switch as "NAME=value", or empty while it has its table value (set or not: the resolved value counts, as
// gate::get reads it, with exact float bits and the token of an enum, since an ordinal could name another policy in a later version).
std::string simSetting(std::string_view name) {
    const auto info = gate::lookupName(name);
    if (!info) throw std::runtime_error("unknown simulation gate");
    gate::detail::Slot& slot = *gate::detail::slotData()[info->index];
    const auto& row = *slot.row;
    std::string value;
    if (info->kind == gate::Kind::String) {
        value = gate::detail::strRead(slot);
        return value == row.defStr ? std::string() : std::string(name) + "=" + value;
    }
    const auto word = gate::detail::load(slot);
    const auto bits = static_cast<std::uint32_t>(word);
    if (info->kind == gate::Kind::Bool) {
        const bool on = (word & gate::detail::kRowBit) != 0;   // presence-rule rows included
        if (on == row.defBool) return {};
        value = on ? "1" : "0";
    } else if (info->kind == gate::Kind::Tri) {
        if (!(bits & 0xFFu)) return {};
        value = (bits & 0xFFu) == 2 ? "1" : "0";
    } else if (info->kind == gate::Kind::Int) {
        if (static_cast<std::int32_t>(bits) == row.defInt) return {};
        value = std::to_string(static_cast<std::int32_t>(bits));
    } else if (info->kind == gate::Kind::Float) {
        if (bits == std::bit_cast<std::uint32_t>(row.defFloat)) return {};
        value = "bits" + std::to_string(bits);
    } else {
        auto tokens = row.tokens;
        for (auto i = bits; i; --i) {
            const auto next = tokens.find('|');
            if (next == tokens.npos) throw std::runtime_error("Unknown simulation policy.");
            tokens.remove_prefix(next + 1);
        }
        auto token = tokens.substr(0, tokens.find('|'));
        auto usual = row.defStr;
        if (name == "MC2_BRAIN_POLICY") { if (token.empty()) token = "auto"; if (usual.empty()) usual = "auto"; }
        // An explicit invalid mode forces legacy over the per-unit FIT modes.
        if (name == "MC2_BRAIN_RUNTIME_FORCE_MODE" && token.empty() && gate::isSet<"MC2_BRAIN_RUNTIME_FORCE_MODE">()) token = "legacy";
        if (token == usual) return {};
        value = std::string(token);
    }
    return std::string(name) + "=" + value;
}
std::vector<std::string> simSettings() {
    std::vector<std::string> changed;
    for (const std::string_view name : {MC2_SIM_GATE_NAMES})
        if (auto text = simSetting(name); !text.empty()) changed.push_back(std::move(text));
    // These readers also consult the spelling independently of get(): forcing import bypasses mod capability checks, while
    // explicit vetoes disable package defaults. The three names are part of the wire value: never rename, only append.
    if (gate::state<"MC2_ASSIMP_MECH_IMPORT">() == gate::Tri::On) changed.emplace_back("MC2_ASSIMP_MECH_IMPORT!forced");
    if (gate::state<"MC2_MECH_IMPORT_ANIMATE">() == gate::Tri::Off) changed.emplace_back("MC2_MECH_IMPORT_ANIMATE!vetoed");
    if (gate::state<"MC2_EQUIPMENT_ADD">() == gate::Tri::Off) changed.emplace_back("MC2_EQUIPMENT_ADD!vetoed");
    // warrior_combat.cpp fires the fixture on presence: set empty or to an unknown token resolves to the table value but still fires.
    if (gate::isSet<"MC2_FX_FORCE_SPAWN">() && !gate::is<"MC2_FX_FORCE_SPAWN", "0">() &&
        std::ranges::none_of(changed, [](const std::string& one) { return one.starts_with("MC2_FX_FORCE_SPAWN="); }))
        changed.emplace_back("MC2_FX_FORCE_SPAWN!set");
    std::ranges::sort(changed);
    return changed;
}
}
save::Digest simSettingsDigest(std::vector<std::string> changed) {
    std::ranges::sort(changed);
    save::Archive identity;
    for (const auto& text : changed) { save::Bytes bytes(text.begin(), text.end()); identity(bytes); }
    if (!identity.good()) throw std::runtime_error("simulation configuration exceeds identity limit");
    return save::sha256(identity.bytes());
}
save::Digest simCodeHash() { return simSettingsDigest(simSettings()); }
std::string simSettingsText() {
    std::string text;
    for (const auto& one : simSettings()) text += one + ";";
    return text.empty() ? std::string("none") : text;
}
std::string simListKey(std::uint32_t rules, const save::Digest& settings) {
    save::Archive key;
    auto number = rules;
    auto digest = settings;
    key(number, digest);
    return digestText(save::sha256(key.bytes())).substr(0, 16);
}
save::Digest simDataHash(const SimFiles& files) {
    save::Archive a;
    for (const auto& [name, bytes] : files) {
        save::Bytes text(name.begin(), name.end());
        auto digest = save::sha256(bytes);
        a(text, digest);
    }
    if (!a.good()) throw std::runtime_error("simulation manifest exceeds limit");
    return save::sha256(a.bytes());
}
namespace {
constexpr std::uint32_t simEntry = 0x53494d01, simRequest = 0x53494d02,
    simChunk = 0x53494d03, simAck = 0x53494d04, simFinish = 0x53494d05;
struct MatchCache {
    std::filesystem::path root;
    explicit MatchCache(std::filesystem::path path) : root(std::move(path)) {}
    ~MatchCache() { std::error_code ec; std::filesystem::remove_all(root, ec); }
};
constexpr std::uint32_t simChunkBytes = 60 * 1024;
constexpr std::size_t simTotalBytes = maxSimDataBytes;
save::Bytes simControl(std::uint32_t kind) { save::Archive a; a(kind); return a.bytes(); }
// The cache root travels as UTF-8 text (the VFS match cache opens it through the UTF-8 path ladder), so a
// Windows profile or temp directory with non-ANSI characters still works.
std::filesystem::path fromUtf8(std::string_view text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }
std::string toUtf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}
unsigned long currentProcessId() { return static_cast<unsigned long>(platform::ProcessId()); }
bool processAlive(unsigned long id) { return id <= 0x7fffffffu && platform::ProcessAlive(static_cast<int>(id)); }
// A killed or crashed peer never ran ~MatchCache. Its directory name carries the owning process id, so the
// next join removes the trees whose owner is gone (a reused id only keeps an orphan a little longer).
void sweepOrphanCaches(const std::filesystem::path& base) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = toUtf8(it->path().filename());
        if (!name.starts_with("mp-")) continue;
        unsigned long owner = 0;
        const auto parsed = std::from_chars(name.data() + 3, name.data() + name.size(), owner);
        if (parsed.ec != std::errc{} || parsed.ptr == name.data() + name.size() || *parsed.ptr != '-') continue;
        if (owner == currentProcessId() || processAlive(owner)) continue;
        std::error_code removal;
        std::filesystem::remove_all(it->path(), removal);
    }
}
// requested may be empty or unusable (read-only install, odd working directory): fall back to the system temp
// directory with bounded attempts; only a machine with no writable location fails the join.
std::filesystem::path createCacheDirectory(std::string_view requested) {
    std::vector<std::filesystem::path> bases;
    std::error_code ec;
    if (!requested.empty()) bases.push_back(fromUtf8(requested));
    if (const auto temp = std::filesystem::temp_directory_path(ec); !ec) bases.push_back(temp / "mc2-mp-cache");
    for (auto& base : bases) {
        if (auto absolute = std::filesystem::absolute(base, ec); !ec) base = std::move(absolute);
        std::filesystem::create_directories(base, ec);
        if (ec || !std::filesystem::is_directory(base, ec)) continue;
        sweepOrphanCaches(base);
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        for (unsigned i = 0; i < 64; ++i) {
            const auto path = base / ("mp-" + std::to_string(currentProcessId()) + "-" + std::to_string(stamp) + "-" + std::to_string(i));
            if (std::filesystem::create_directory(path, ec) && !ec) return path;
        }
    }
    throw std::runtime_error("cannot create a simulation data cache directory");
}
// Joins the cache root and a manifest name, refusing anything that is not a valid name or would leave the root.
std::filesystem::path cacheFile(std::string_view root, std::string_view name) {
    if (root.empty() || !simDataPath(name)) throw std::runtime_error("unsafe simulation data name");
    const auto base = fromUtf8(root).lexically_normal();
    auto path = (base / fromUtf8(name)).lexically_normal();
    const auto relative = path.lexically_relative(base);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") throw std::runtime_error("simulation data name escapes the cache");
    return path;
}
}
SimTransfer::SimTransfer(bool host, SimFiles source, std::string cacheBase) : files(std::move(source)), host_(host) {
    for (const auto& [name, bytes] : files) {
        total_ += bytes.size();
        if (!simDataPath(name) || name.size() > 512 || bytes.size() > save::maxFileBytes || total_ > simTotalBytes)
            throw std::runtime_error("invalid or oversized simulation data");
        installedDigests_.emplace(name, save::sha256(bytes));
    }
    if (files.size() > maxSimFiles) throw std::runtime_error("simulation manifest exceeds file limit");
    total_ = 0;
    if (!host_) {
        // A private cache, held alive by the mounted VFS snapshot and removed with it.
        const auto path = createCacheDirectory(cacheBase);
        cacheRoot = toUtf8(path);
        cacheLease = std::make_shared<MatchCache>(path);
    }
}
save::Bytes SimTransfer::begin() { return host_ ? next() : save::Bytes{}; }
void SimTransfer::entryFields(save::Archive& a, Entry& entry) {
    save::Bytes text(entry.name.begin(), entry.name.end());
    a.sequence(text, 512); a(entry.size, entry.digest);
    if (a.reading()) entry.name.assign(text.begin(), text.end());
}
void SimTransfer::prepareChunk() {
    const auto& entry = needed_.front();
    name_ = entry.name; size_ = entry.size; digest_ = entry.digest; offset_ = 0;
    incoming_.reset();
    if (!host_) {
        const auto path = cacheFile(cacheRoot, name_);
        std::filesystem::create_directories(path.parent_path());
        auto stream = std::make_shared<std::ofstream>(path, std::ios::binary | std::ios::trunc); // path-audit: loose-only; private match cache
        if (!*stream) throw std::runtime_error("cannot create match cache file");
        incoming_ = std::move(stream);
    }
}
void SimTransfer::restart() {
    phase_ = Phase::Entry; ready = false; error.clear();
    accepted_.clear(); manifest_ = save::Archive{}; batch_.clear(); needed_.clear(); batchEnd_.clear();
    name_.clear(); incoming_.reset(); size_ = offset_ = 0; total_ = 0;
}
save::Bytes SimTransfer::next() {
    if (!needed_.empty()) { prepareChunk(); return chunk(); }
    auto it = batchEnd_.empty() ? files.begin() : files.upper_bound(batchEnd_);
    if (it == files.end()) {
        phase_ = Phase::Finish;
        save::Archive a;
        auto kind = simFinish;
        if (!manifest_.good()) throw std::runtime_error("simulation manifest exceeds limit");
        auto digest = save::sha256(manifest_.bytes());
        a(kind, digest);
        return a.bytes();
    }
    batch_.clear();
    for (; it != files.end() && batch_.size() < 128; ++it) {
        const auto& [name, bytes] = *it;
        batch_.push_back({name, static_cast<std::uint32_t>(bytes.size()), installedDigests_.at(name)});
        save::Bytes text(name.begin(), name.end());
        manifest_(text, batch_.back().digest);
        batchEnd_ = name;
    }
    save::Archive a;
    auto kind = simEntry;
    a(kind); a.sequence(batch_, 128, entryFields);
    phase_ = Phase::Request;
    return a.bytes();
}
save::Bytes SimTransfer::chunk() {
    const auto& source = files.at(name_);
    const auto count = (std::min)(simChunkBytes, size_ - offset_);
    save::Bytes bytes(source.begin() + offset_, source.begin() + offset_ + count);
    offset_ += count;
    save::Archive a;
    auto kind = simChunk;
    a(kind); a.sequence(bytes, simChunkBytes);
    phase_ = Phase::Ack;
    return a.bytes();
}
save::Bytes SimTransfer::stream() {
    return host_ && phase_ == Phase::Ack && offset_ < size_ ? chunk() : save::Bytes{};
}
save::Bytes SimTransfer::receive(std::span<const std::uint8_t> packet) {
    try {
    if (!error.empty()) return {};
    auto bad = [&]() -> save::Bytes { error = "invalid simulation data transfer"; return {}; };
    if (ready || packet.size() > maxPacketBytes) return bad();
    save::Archive a(packet);
    std::uint32_t kind = 0;
    a(kind);
    if (host_) {
        if (phase_ == Phase::Request && kind == simRequest) {
            save::Bytes needed;
            a.sequence(needed, 128);
            if (!a.finish() || needed.size() != batch_.size()) return bad();
            for (std::size_t i = 0; i < needed.size(); ++i) {
                if (needed[i] > 1) return bad();
                if (needed[i]) needed_.push_back(batch_[i]);
            }
            return next();
        }
        if (phase_ == Phase::Ack && kind == simAck && a.finish()) {
            if (offset_ != size_) return bad();
            needed_.pop_front();
            return next();
        }
        if (phase_ == Phase::Finish && kind == simAck && a.finish()) { contentHash = simDataHash(files); ready = true; return {}; }
        return bad();
    }
    if (phase_ == Phase::Entry && kind == simEntry) {
        a.sequence(batch_, 128, entryFields);
        if (!a.finish() || batch_.empty() || accepted_.size() + batch_.size() > maxSimFiles) return bad();
        save::Bytes needed;
        for (const auto& entry : batch_) {
            if (!simDataPath(entry.name) || (!batchEnd_.empty() && entry.name <= batchEnd_) ||
                entry.size > save::maxFileBytes || total_ + entry.size > simTotalBytes) return bad();
            batchEnd_ = entry.name; total_ += entry.size;
            save::Bytes text(entry.name.begin(), entry.name.end());
            auto digest = entry.digest;
            manifest_(text, digest);
            const auto local = files.find(entry.name);
            bool missing = true;
            if (local != files.end()) {
                auto& [name, bytes] = *local;
                missing = bytes.size() != entry.size || installedDigests_.at(name) != entry.digest;
                // Keep the exact bytes we hashed. Spooling even identical installs to a
                // slow proof drive used to block startup on thousands of writes and reopens.
                if (!missing) accepted_.emplace(name, std::move(bytes));
                else save::Bytes{}.swap(bytes);
            }
            // These legacy decoders are not a network trust boundary. Never
            // request their input unless the installed bytes already match.
            if (missing && localSimAsset(entry.name)) {
                error = "The two PCs have different model or animation mods (\"" + entry.name + "\"). Turn on the same mods on both PCs, or restart the game without a campaign, and try again.";
                return {};
            }
            needed.push_back(missing ? 1 : 0);
            if (missing) needed_.push_back(entry);
        }
        if (!needed_.empty()) { prepareChunk(); phase_ = Phase::Chunk; }
        save::Archive reply;
        kind = simRequest;
        reply(kind); reply.sequence(needed, 128);
        return reply.bytes();
    }
    if (phase_ == Phase::Chunk && kind == simChunk) {
        save::Bytes bytes;
        a.sequence(bytes, simChunkBytes);
        if (!a.finish() || bytes.size() > size_ - offset_ || (bytes.empty() && size_)) return bad();
        incoming_->write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        if (!*incoming_) { error = "cannot write match cache"; return {}; }
        offset_ += static_cast<std::uint32_t>(bytes.size());
        if (offset_ == size_) {
            incoming_->flush();
            if (!*incoming_) { error = "cannot flush match cache"; return {}; }
            incoming_.reset();
            std::ifstream input(cacheFile(cacheRoot, name_), std::ios::binary); // path-audit: loose-only; private match cache
            save::Bytes verified(size_);
            if (!input.read(reinterpret_cast<char*>(verified.data()), size_) || save::sha256(verified) != digest_) {
                error = "simulation data SHA-256 mismatch"; return {};
            }
            accepted_.emplace(name_, save::Bytes{});
            verifiedDigests_.emplace(name_, digest_);
            needed_.pop_front();
            if (needed_.empty()) phase_ = Phase::Entry;
            else prepareChunk();
            return simControl(simAck);
        }
        return {};
    }
    if (phase_ == Phase::Entry && kind == simFinish) {
        save::Digest digest{};
        a(digest);
        if (!a.finish() || !manifest_.good() || digest != save::sha256(manifest_.bytes())) return bad();
        contentHash = digest; files = std::move(accepted_); ready = true;
        return simControl(simAck);
    }
    return bad();
    } catch (const std::exception& exception) {
        error = "simulation cache failure: " + std::string(exception.what()); return {};
    }
}
static save::Bytes readVerified(std::string_view root, const std::string& name, const save::Digest& digest) {
    std::ifstream input(cacheFile(root, name), std::ios::binary | std::ios::ate); // path-audit: loose-only; private match cache
    const auto size = input.tellg();
    if (size < 0 || size > static_cast<std::streamoff>(save::maxFileBytes)) throw std::runtime_error("invalid match cache file");
    save::Bytes bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) throw std::runtime_error("cannot read match cache: " + name);
    if (save::sha256(bytes) != digest) throw std::runtime_error("match cache file changed after verification: " + name);
    return bytes;
}
void SimTransfer::verifyCache(const std::function<void()>& checkpoint) const {
    // Only downloads have disk records. Verify one at a time to bound peak memory.
    for (const auto& [name, digest] : verifiedDigests_) {
        readVerified(cacheRoot, name, digest);
        if (checkpoint) checkpoint();
    }
}
SimFiles SimTransfer::readFiles() const {
    auto result = files;
    for (const auto& [name, digest] : verifiedDigests_) result.at(name) = readVerified(cacheRoot, name, digest);
    return result;
}
bool LobbyState::isPacket(std::span<const std::uint8_t> packet) {
    return packet.size() >= 4 && packet[0] >= 1 && packet[0] <= 6 &&
        packet[1] == 'B' && packet[2] == 'O' && packet[3] == 'L';
}
namespace {
constexpr std::uint32_t lobbyReadyKind = 0x4c4f4201, lobbyOfferKind = 0x4c4f4202, lobbyStartKind = 0x4c4f4203,
    lobbyCancelKind = 0x4c4f4204, lobbyGoKind = 0x4c4f4205, lobbyGoAckKind = 0x4c4f4206;
save::Bytes lobbyNumber(std::uint32_t kind, std::uint32_t number) {
    save::Archive a;
    a(kind, number);
    return a.bytes();
}
}
void LobbyState::stopCount() {
    counting = goSent_ = false;
}
unsigned LobbyState::secondsLeft(Clock::time_point now) const {
    if (!counting || now >= deadline) return 0;
    return static_cast<unsigned>(std::chrono::ceil<std::chrono::seconds>(deadline - now).count());
}
save::Bytes LobbyState::offer() {
    if (!hosting) return {};
    save::Archive a;
    std::uint32_t kind = lobbyOfferKind;
    std::vector<std::uint8_t> name(mission.begin(), mission.end());
    ++revision;
    a(kind); a.sequence(name, 32); a(revision, rules.difficulty, rules.unlimitedAmmo);
    offered = true;
    return a.bytes();
}
save::Bytes LobbyState::change(std::string_view newMission, Rules newRules) {
    if (!hosting || !offered || started || committed() || !error.empty()) return {};
    if (newMission == mission && newRules == rules) return {};
    if (counting) outbox.push_back(lobbyNumber(lobbyCancelKind, proposal));
    stopCount();
    mission = std::string(newMission);
    rules = newRules;
    localReady = peerReady = false;
    return offer();
}
save::Bytes LobbyState::ready(bool value) {
    if (!offered || started || committed() || !error.empty()) return {};
    localReady = value;
    if (!value && counting) {
        // Within the count: the host is told with this mark, and stops the start on both sides.
        if (hosting) outbox.push_back(lobbyNumber(lobbyCancelKind, proposal));
        stopCount();
    }
    save::Archive a;
    std::uint32_t kind = lobbyReadyKind;
    a(kind, value, revision);
    return a.bytes();
}
save::Bytes LobbyState::start(Clock::time_point now) {
    if (!hosting || !canStart()) return {};
    counting = true;
    goSent_ = false;
    ++proposal;
    deadline = now + std::chrono::seconds(countdownSeconds);
    save::Archive a;
    std::uint32_t kind = lobbyStartKind;
    a(kind, proposal, revision);
    return a.bytes();
}
void LobbyState::advance(Clock::time_point now) {
    if (!hosting || !counting || goSent_ || now < deadline || !error.empty()) return;
    goSent_ = true;
    outbox.push_back(lobbyNumber(lobbyGoKind, proposal));
}
void LobbyState::receive(std::span<const std::uint8_t> packet, Clock::time_point now) {
    if (!error.empty()) return;
    save::Archive a(packet);
    std::uint32_t kind = 0;
    a(kind);
    if (kind == lobbyOfferKind && !hosting) {
        std::vector<std::uint8_t> name;
        a.sequence(name, 32);
        std::uint32_t number = 0, difficulty = 0, ammo = 0;
        a(number, difficulty, ammo);
        const std::string selected(name.begin(), name.end());
        if (selected.size() != 6 || selected.substr(0, 4) != "mc2_" ||
            selected.substr(4) < "01" || selected.substr(4) > "24" ||
            selected.find_first_not_of("0123456789", 4) != selected.npos) a.reject("stock mission required");
        if (number <= revision || !validMatchSettings(difficulty, ammo)) a.reject("lobby offer out of order");
        if (!started && a.finish()) {
            mission = selected;
            rules = {difficulty, ammo};
            revision = number;
            offered = true;
            localReady = peerReady = false;   // another offer: both decide again
            stopCount();
            return;
        }
    } else if (kind == lobbyReadyKind && offered) {
        bool value = false;
        std::uint32_t number = 0;
        a(value, number);
        if (a.finish()) {
            if (started || number != revision) return;   // a mark for an offer that is gone, or after the commitment
            peerReady = value;
            if (!value && counting) {
                // The guest's mark is the host's to act on; the host's own is only a notice of the stop.
                if (hosting) outbox.push_back(lobbyNumber(lobbyCancelKind, proposal));
                stopCount();
            }
            return;
        }
    } else if (kind == lobbyStartKind && !hosting && offered && peerReady && localReady && !started && !counting) {
        std::uint32_t number = 0, offerNumber = 0;
        a(number, offerNumber);
        if (a.finish() && offerNumber == revision) {
            counting = true;
            proposal = number;
            deadline = now + std::chrono::seconds(countdownSeconds);
            return;
        }
    } else if (kind == lobbyStartKind && !hosting && offered && !started) {
        return;   // a start of an offer this player no longer agrees to: the answer to the go stops it
    } else if (kind == lobbyCancelKind && !hosting) {
        std::uint32_t number = 0;
        a(number);
        if (a.finish()) { if (counting && number == proposal) stopCount(); return; }
    } else if (kind == lobbyGoKind && !hosting) {
        std::uint32_t number = 0;
        a(number);
        if (a.finish()) {
            if (counting && number == proposal && localReady && peerReady && !started) {
                started = true;
                counting = false;
                outbox.push_back(lobbyNumber(lobbyGoAckKind, number));
            }
            return;
        }
    } else if (kind == lobbyGoAckKind && hosting) {
        std::uint32_t number = 0;
        a(number);
        if (a.finish()) {
            if (counting && goSent_ && number == proposal && localReady && peerReady && !started) { started = true; counting = false; }
            return;
        }
    }
    error = "MP invalid lobby message or premature start";
}
void LinkSetup::stop(std::string_view reason) {
    if (error.empty()) error = reason;
    phase = Phase::Stopped;
}
std::optional<LinkSetup::Control> LinkSetup::begin(std::uint32_t now) {
    if (phase != Phase::Identity) { stop("MP duplicate identity"); return {}; }
    phase = Phase::Settling;
    lastFrame = settleBegan = now;
    return {};
}
std::optional<LinkSetup::Control> LinkSetup::frame(std::uint32_t now) {
    if (phase != Phase::Settling) return {};
    settledFrames = now - lastFrame < 50 ? settledFrames + 1 : 0;
    lastFrame = now;
    if (!localSettled && (settledFrames >= 30 || now - settleBegan >= 6000)) {   // a slow menu still settles
        localSettled = true;
        return Control{7, 0};
    }
    if (localSettled && peerSettled) {
        phase = Phase::Measuring;
        probe = now;
        if (hosting) return Control{3, probe};
    }
    return {};
}
std::optional<LinkSetup::Control> LinkSetup::receive(Control message, std::uint32_t now) {
    if (phase == Phase::Settling && message.kind == 7 && !peerSettled && message.value == 0) {
        peerSettled = true;
        return {};
    }
    // The host may send its first probe in the same service batch as our ready ACK.
    if (phase == Phase::Settling && !hosting && localSettled && peerSettled && message.kind == 3)
        phase = Phase::Measuring;
    if (phase == Phase::Settling) { stop("MP invalid timing negotiation"); return {}; }
    if (phase != Phase::Measuring) { stop("MP unexpected setup packet"); return {}; }
    if (!hosting && message.kind == 3 && samples < 4) { ++samples; return Control{4, message.value}; }
    if (hosting && message.kind == 4 && samples < 4 && message.value == probe) {
        const auto measured = now - probe;
        if (samples) {
            const auto variation = measured > previous ? measured - previous : previous - measured;
            jitter = samples == 1 ? variation : (std::min)(jitter, variation);
        }
        previous = measured;
        // The minimum pair excludes one-off post-load frame stalls from input latency.
        rtt = samples == 0 ? measured : (std::min)(rtt, measured);
        if (++samples < 4) { probe = now; return Control{3, probe}; }
        delay = delayForRtt(rtt, jitter);
        return Control{5, delay};
    }
    if (!hosting && message.kind == 5 && samples == 4 && message.value >= 3 && message.value <= 12) {
        delay = message.value;
        phase = Phase::Ready;
        return Control{6, delay};
    }
    if (hosting && message.kind == 6 && samples == 4 && message.value == delay) {
        phase = Phase::Ready;
        return {};
    }
    stop("MP invalid timing negotiation");
    return {};
}
#ifdef MC2_NET_RUNTIME_TESTS
bool testResumeChannel() {
    Channel a, b;
    a.id.role = 1;
    turncrypto::randomBytes(a.secret);
    b.secret = a.secret;
    turncrypto::randomBytes(a.id.guest);
    turncrypto::randomBytes(a.id.host);
    b.id.guest = a.id.guest;
    b.id.host = a.id.host;
    Stamp stamp;
    const auto read = [&](std::span<const std::uint8_t> bytes) { return b.verify(bytes, stamp) && b.matches(stamp); };
    const auto proof = a.sign(Kind::Proof);
    if (!read(proof)) return false;
    b.secret[0] ^= 1;
    if (read(proof)) return false;
    b.secret = a.secret;
    ++b.id.host[0];
    if (read(proof)) return false;
    --b.id.host[0];
    const auto record = a.sign(Kind::Data);
    if (!read(record) || !b.accept(stamp) || b.accept(stamp)) return false;
    ++b.id.generation;
    return !read(record) && !read(proof);
}
bool testResumeClock() {
    Outage g;
    g.pong = 0xfffffff0u;
    if (!g.freshPong(20, 5) || g.freshPong(20, 0xffffffe0u) || g.freshPong(20, 21)) return false;
    if (g.silent(3999) || !g.silent(4000)) return false;
    g.lost(4000);
    if (g.left(4000) != 60) return false;
    g.lost(45000);
    if (g.left(63999) != 1 || g.left(64000)) return false;
    g.active = false;
    g.lost(65000);
    return g.left(65000) == 60;
}
#endif
struct Session::Impl {
    // open() initializes before publishing to worker; destruction joins before cleanup.
    // mutex protects every field below, all ENet calls, setup, identity and packet queues.
    // worker itself is owner-thread-only; no reference into protected state escapes.
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;
    bool stopping = false;
    std::vector<save::Bytes> received;
    std::size_t queuedBytes = 0;
    std::uint32_t loadEpoch = 0, peerLoadedEpoch = 0;
    bool localLoaded = false, loadedSent = false, missionTransportReady = false;
    ENetHost* host = nullptr;
    ENetPeer* peer = nullptr;
    // The match's link to the same partner: the secret of the first handshake, the identity of the live link and the one being offered.
    Channel channel, offer;
    Outage gap;
    ENetAddress original{};
    bool keyed = false, signedLink = false, probing = false, leaving = false, offerLive = false, markerPending = false;
    bool terminalSent = false, terminalAcked = false;
    // Back to the waiting room after a mission: each game says so with a signed record. Only when this game has sent its own and has
    // read the other's does the link go back to what it was before the mission (unsigned records, no load barrier), on both sides at once.
    bool roomWanted = false, roomSent = false, peerRoom = false, roomDone = false;
    Identity identity;
    std::optional<Identity> peerIdentity;
    std::unique_ptr<SimTransfer> transfer;
    std::set<std::string> localKeys;   // this PC's mod files: verified by the hello, never transferred, read from the install
    SimFiles hostFiles; // The host's files stay here: mounting moves them out of the transfer, a next visitor still needs them.
    bool transferStarted = false, transferReady = false, matchMounted = false, closing = false;
    std::string error;
    bool initialized = false;
    LinkSetup setup;
    Session::Timeouts timeouts;
    std::chrono::steady_clock::time_point teardownDeadline{}, visitorSince{}, progressAt{};
    std::chrono::steady_clock::time_point loadProgress{};
    static constexpr std::size_t maxQueuedPackets = 4096;
    static constexpr std::chrono::seconds visitorIdle{30};
    std::uint32_t closeCode = Session::closeLost, peerCloseCode = Session::closeLost;
    std::uint32_t version = protocolVersion, refusals = 0;
    std::string refusal;
    void refuse(std::string text) { refusal = std::move(text); ++refusals; }
    // Host: the visitor is gone before the link is ready; the lobby waits for the next one.
    void dropVisitor() {
        peer = nullptr;
        peerIdentity.reset();
        channel = {};
        keyed = false;
        transferStarted = transferReady = false;
        loadProgress = {};
        if (transfer) {
            if (transfer->files.size() != hostFiles.size()) transfer->files = hostFiles;   // mounting moved them out
            transfer->restart();
        }
        setup = LinkSetup{};
        setup.hosting = true;
    }
    bool loaded() const {
        return !loadEpoch ||
            (localLoaded && loadedSent && peerLoadedEpoch == loadEpoch);
    }
    // Internet play. The intercept runs inside enet_host_service on the worker, with the mutex held.
    NatAgent nat;
    PortMapper mapper;
    bool wantConnect = false;   // a meeting guest: connect to the first address that answered
    struct Resolving { std::mutex mutex; int done = 0; std::array<Endpoint, 2> found{}; };
    std::shared_ptr<Resolving> resolving;
    std::vector<std::string> home;   // NatReport::home, asked once per natStart
    Endpoint turnServer{};   // the relay server, when one is known
    static constexpr std::uint32_t relayMtu = 1200;   // a relayed datagram grows by up to 36 bytes; direct matches keep ENet's default
    static inline thread_local Impl* serviced = nullptr;
    static int intercept(ENetHost* enet, ENetEvent*) {
        if (!serviced) return 0;
        Endpoint from{ENET_NET_TO_HOST_32(enet->receivedAddress.host), enet->receivedAddress.port};
        std::span<const std::uint8_t> packet{enet->receivedData, enet->receivedDataLength};
        auto& route = serviced->nat.route;
        if (!route || route->failed()) return serviced->nat.onPacket(from, packet) ? 1 : 0;
        try {
            if (route->receive(from, packet, enet_time_get())) return 1;
            // ENet gets the guest's own address and the bytes without the relay's wrapping, in its own receive buffer.
            if (packet.data() != enet->receivedData) std::memmove(enet->receivedData, packet.data(), packet.size());
            enet->receivedDataLength = packet.size();
            enet->receivedAddress.host = ENET_HOST_TO_NET_32(from.ip);
            enet->receivedAddress.port = from.port;
            return 0;
        } catch (...) {
            return -1;
        }
    }
    // A datagram that is not ENet's (meeting and relay control): straight to the socket.
    static int rawSend(ENetHost* enet, const Datagram& datagram) {
        ENetAddress to{ENET_HOST_TO_NET_32(datagram.to.ip), datagram.to.port};
        ENetBuffer buffer;
        buffer.data = const_cast<std::uint8_t*>(datagram.bytes.data());
        buffer.dataLength = datagram.bytes.size();
        return enet_socket_send(enet->socket, &to, &buffer, 1);   // nonblocking; a lost datagram is the normal case
    }
    // Every ENet datagram of a meeting session. Only the host of a relayed match changes it: the relay server wraps it for the guest.
    static int ENET_CALLBACK sendDatagram(ENetHost* enet, const ENetAddress* destination, const ENetBuffer* buffers, std::size_t count, void* context) {
        auto& self = *static_cast<Impl*>(context);
        try {
            const auto& route = self.nat.route;
            if (!route || route->route() != RelayPath::Route::Relay || !self.setup.hosting) return enet_socket_send(enet->socket, destination, buffers, count);
            const Endpoint peer{ENET_NET_TO_HOST_32(destination->host), destination->port};
            if (!route->ready() || route->target() != peer) return -1;
            std::array<std::uint8_t, ENET_PROTOCOL_MAXIMUM_MTU> gathered;
            std::size_t used = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const auto n = buffers[i].dataLength;
                if (n > gathered.size() - used) return -1;
                if (n) std::memcpy(gathered.data() + used, buffers[i].data, n);
                used += n;
            }
            if (!used || used > relayMtu) return -1;
            const int sent = rawSend(enet, route->outgoing(peer, {gathered.data(), used}));
            return sent <= 0 ? sent : static_cast<int>(used);   // ENet counts its own datagram length
        } catch (...) {
            return -1;
        }
    }
    void natPump();
    void start(ENetAddress* bind, ENetAddress* connect, bool meeting);
    void connectTo(const ENetAddress& address);
    void service(std::unique_lock<std::mutex>& lock);
    save::Digest mountLocked(std::unique_lock<std::mutex>& lock);
    ~Impl() {
        { std::lock_guard lock(mutex); stopping = true; }
        wake.notify_one();
        if (worker.joinable()) worker.join();
        mapper.stop();
        std::unique_lock lock(mutex);
        closing = true;
        teardownDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts.teardown);
        if (peer && peer->state != ENET_PEER_STATE_DISCONNECTED) enet_peer_disconnect_later(peer, signedLink && !leaving ? Session::closeLeft : closeCode);
        while (peer && peer->state != ENET_PEER_STATE_DISCONNECTED) {
            service(lock);
            if (peer->state != ENET_PEER_STATE_DISCONNECTED)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (host && nat.route) {   // the allocation outlives ENet's last disconnect packets
            try {
                std::vector<Datagram> out;
                nat.route->close(out);
                for (const auto& datagram : out) rawSend(host, datagram);
            } catch (...) {}   // an allocation that is not deleted ends by itself
        }
        if (host) enet_host_destroy(host);
        if (initialized) enet_deinitialize();
    }
    void fail(std::string message, std::uint32_t code = Session::closeFault) {
        if (!error.empty()) return;
        if (signedLink && !probing && !leaving && peer) { leaving = true; save::Archive a; a(code); secure(Kind::Close, a.bytes()); }
        error = std::move(message);
        // A deliberate end of this game is no lost link: the other game gets the reason as a signed record, ahead of the disconnect.
        setup.stop(error);
        teardownDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts.teardown);
        if (peer) { enet_peer_disconnect(peer, code); enet_host_flush(host); }
    }
    void transmit(std::span<const std::uint8_t> bytes, Wire type = Wire::Application) {
        save::Bytes framed{static_cast<std::uint8_t>(type)};
        framed.insert(framed.end(), bytes.begin(), bytes.end());
        auto* outgoing = enet_packet_create(framed.data(), framed.size(), ENET_PACKET_FLAG_RELIABLE);
        if (!outgoing) { fail("ENet packet allocation failed"); return; }
        // Only file payloads use the bulk channel; control barriers retain ordering.
        const bool bulk = type == Wire::Sync && bytes.size() >= 4 && bytes[0] == 3;
        if (enet_peer_send(peer, bulk ? 1 : 0, outgoing) < 0) {
            enet_packet_destroy(outgoing); fail("ENet send failed");
        }
    }
    static bool endRecord(std::span<const std::uint8_t> bytes) {
        return bytes.size() >= 4 && bytes[0] == 3 && !bytes[1] && !bytes[2] && !bytes[3];   // the match end of Lockstep
    }
    void secure(Kind kind, std::span<const std::uint8_t> data = {}) {
        if (peer) transmit(channel.sign(kind, data), Wire::Signed);
    }
    void offered(Kind kind) {
        if (peer) transmit(offer.sign(kind), Wire::Signed);
    }
    // The first moment both games are loaded: from here every record is signed with the secret of the first handshake.
    void enterMission() {
        if (signedLink || !loadEpoch || !loaded() || !error.empty()) return;
        if (!keyed || !peer) { fail("MP missing session secret"); return; }
        channel.id.version = version;
        channel.id.role = setup.hosting ? 0u : 1u;
        channel.tx = channel.rx = 0;
        original = peer->address;
        gap = {};
        gap.heard = gap.ping = gap.pong = enet_time_get();
        probing = leaving = markerPending = terminalSent = terminalAcked = false;
        signedLink = missionTransportReady = true;
    }
    void toRoom() {
        signedLink = missionTransportReady = probing = leaving = markerPending = offerLive = false;
        loadEpoch = peerLoadedEpoch = 0;
        localLoaded = loadedSent = false;
        terminalSent = terminalAcked = false;
        roomWanted = roomSent = peerRoom = false;
        roomDone = true;
        gap = {};
        loadProgress = {};
        received.clear();   // records of the mission that is over
        queuedBytes = 0;
    }
    // On a lost link the record waits: the game that wants the room says so as soon as the link is back.
    void sendRoom() {
        if (!roomWanted || roomSent || !signedLink || probing || leaving || !peer || !error.empty()) return;
        secure(Kind::Room);
        roomSent = true;
        if (peerRoom) toRoom();
    }
    void lose(std::uint32_t now) {
        if (peer) enet_peer_reset(peer);
        peer = nullptr;
        gap.lost(now);
        probing = true;
        offerLive = markerPending = false;
    }
    bool halfOpenVisitor() const {
        return setup.hosting && !peer && host->peers[0].state == ENET_PEER_STATE_ACKNOWLEDGING_CONNECT;
    }
    void monitor(std::uint32_t now) {
        sendRoom();
        if (!signedLink || leaving) return;
        // The result screen has no lockstep pump to acknowledge a restored link.
        if (gap.atResult && !probing) gap.active = false;
        if (gap.active && !gap.left(now)) {
            gap.expired = true;
            fail("MP peer disconnected", Session::closeLost);   // the other game ends as it lost the link, not as a fault
            return;
        }
        if (probing) {
            // ENet occupies the only slot even before it delivers CONNECT.
            if (halfOpenVisitor()) enet_peer_timeout(&host->peers[0], 8, 3000, 3000);
            // A visitor that does not prove itself within three seconds frees the only place again.
            if (peer && now - gap.started >= 3000) lose(now);
            if (!setup.hosting && !peer && now - gap.started >= 250 && !(nat.route && nat.route->failed())) {
                connectTo(original);
                gap.started = now;
            }
        } else if (gap.silent(now)) lose(now);
        else if (now - gap.ping >= 1000) {
            gap.ping = now;
            save::Archive a;
            a(now);
            secure(Kind::Ping, a.bytes());
        }
    }
    // A new ENet connection while the match is paused: only the same address as the first one may try, and nothing changes until
    // the proof of the secret is through.
    void candidate(ENetPeer* visitor, unsigned protocol) {
        if (!probing || (peer && peer != visitor) || visitor->address.host != original.host || visitor->address.port != original.port ||
            (setup.hosting && protocol != version)) { enet_peer_reset(visitor); return; }
        peer = visitor;
        enet_peer_timeout(peer, 8, timeouts.minimum, timeouts.maximum);
        gap.started = enet_time_get();
        offerLive = false;
        if (!setup.hosting) {
            offer = channel;
            turncrypto::randomBytes(offer.id.guest);
            offered(Kind::Request);
        }
    }
    void resumed(std::uint32_t now) {
        channel.id = offer.id;
        channel.tx = channel.rx = 0;
        probing = offerLive = false;
        roomSent = false;   // a Room record of the old link may have been lost with it
        gap.heard = gap.ping = gap.pong = now;
        ++gap.attempt;
        markerPending = true;
        if (received.size() >= maxQueuedPackets) fail("MP receive queue exceeds limit");
        else received.emplace_back();   // the empty record: what came before is the old link's, what follows the new one's
    }
    // One signed record of the paused or the running match. True: `bytes` is now a game record for the caller.
    bool verified(std::span<const std::uint8_t>& bytes) {
        Stamp stamp;
        enterMission();   // the other game can be through its barrier, and signing, before this worker saw the end of its own
        if (!keyed || !signedLink || !peer || !channel.verify(bytes, stamp)) return false;
        const auto kind = static_cast<Kind>(stamp.kind);
        const auto now = enet_time_get();
        if (probing) {
            if (stamp.sequence || !bytes.empty()) return false;
            const auto& id = channel.id;
            if (setup.hosting) {
                if (kind == Kind::Request) {
                    if (stamp.generation > id.generation || stamp.guest == id.guest) return false;
                    offer = channel;
                    offer.id.guest = stamp.guest;
                    turncrypto::randomBytes(offer.id.host);
                    offer.id.generation = id.generation + 1;
                    offerLive = true;
                    offered(Kind::Challenge);
                } else if (kind == Kind::Proof && offerLive && offer.matches(stamp)) {
                    offered(Kind::Accepted);
                    resumed(now);
                }
            } else if (kind == Kind::Challenge) {
                if (stamp.guest != offer.id.guest || stamp.generation <= id.generation) return false;
                offer.id.generation = stamp.generation;
                offer.id.host = stamp.host;
                offerLive = true;
                offered(Kind::Proof);
            } else if (kind == Kind::Accepted && offerLive && offer.matches(stamp)) resumed(now);
            return false;
        }
        if (kind < Kind::Data || !channel.accept(stamp)) return false;
        if (kind == Kind::Data) {
            if (endRecord(bytes)) secure(Kind::Receipt);
            return true;
        }
        if (kind == Kind::Close) {
            save::Archive a(bytes);
            std::uint32_t code{};
            a(code);
            if (a.finish()) peerCloseCode = code;
            leaving = true;
            fail("MP peer disconnected", Session::closeLeft);
        } else if (kind == Kind::Room) {
            peerRoom = true;
            if (roomSent) toRoom();
        } else if (kind == Kind::Leave || kind == Kind::Desync) {
            peerCloseCode = kind == Kind::Leave ? Session::closeLeft : Session::closeDesync;
            leaving = true;
            fail("MP peer disconnected");
        } else if (kind == Kind::Ping) secure(Kind::Pong, bytes);
        else if (kind == Kind::Pong) {
            save::Archive a(bytes);
            std::uint32_t when{};
            a(when);
            if (a.finish() && gap.freshPong(now, when)) {
                gap.pong = when;
                gap.heard = now;
            }
        } else if (kind == Kind::Receipt) terminalAcked = true;
        return false;
    }
    void control(std::optional<LinkSetup::Control> message) {
        if (!message) return;
        save::Archive a;
        a(message->kind, message->value);
        transmit(a.bytes(), Wire::Timing);
    }
};
Session::Session() : Session(Timeouts{}) {}
Session::Session(Timeouts timeouts) : impl_(std::make_unique<Impl>()) {
    if (!timeouts.minimum || timeouts.minimum > timeouts.maximum || timeouts.maximum > 30000 ||
        !timeouts.teardown || timeouts.teardown > 3000) throw std::invalid_argument("invalid MP transport timeouts");
    impl_->timeouts = timeouts;
}
Session::~Session() = default;
void Session::open(bool hosting, std::string_view endpoint, Identity identity, SimFiles files, std::string cacheBase) {
    if (impl_->host) throw std::runtime_error("MP session already open");
    (void)hello(identity, impl_->version); // Reject invalid local identities inside the startup error boundary.
    if (enet_initialize() != 0) throw std::runtime_error("ENet initialization failed");
    impl_->initialized = true;
    impl_->identity = std::move(identity);
    if (hosting && impl_->identity.syncData) impl_->hostFiles = files;
    if (impl_->identity.syncData) impl_->transfer = std::make_unique<SimTransfer>(hosting, std::move(files), std::move(cacheBase));
    impl_->setup.hosting = hosting;
    if (endpoint.empty()) endpoint = "127.0.0.1:23460";
    const auto colon = endpoint.find(':');
    const std::string ip(endpoint.substr(0, colon));
    unsigned port = 23460;
    if (colon != std::string_view::npos) {
        auto value = endpoint.substr(colon + 1);
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), port);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) port = 0;
    }
    ENetAddress address{};
    // A guest may type a PC's name too; 255.255.255.255 asks the local network, and ENet takes the first waiting host that answers.
    if (!port || port > 65535 ||
        (enet_address_set_host_ip(&address, ip.c_str()) != 0 && (hosting || enet_address_set_host(&address, ip.c_str()) != 0)) ||
        (!hosting && address.host == ENET_HOST_ANY)) throw std::runtime_error("invalid MP endpoint (IP:port or PC name:port required)");
    address.port = static_cast<enet_uint16>(port);
    impl_->start(hosting ? &address : nullptr, hosting ? nullptr : &address, false);
}
void Session::openForMeeting(bool hosting, std::string_view bindEndpoint, Identity identity, SimFiles files, std::string cacheBase) {
    if (impl_->host) throw std::runtime_error("MP session already open");
    (void)hello(identity, impl_->version);
    std::string text(bindEndpoint.empty() ? std::string_view("0.0.0.0:23460") : bindEndpoint);
    const bool anyPort = text.size() > 2 && text.compare(text.size() - 2, 2, ":0") == 0;
    if (anyPort) text.back() = '1';
    const auto bind = parseEndpoint(text);
    if (!bind) throw std::runtime_error("invalid MP endpoint (IP:port required)");
    ENetAddress address{};
    address.host = ENET_HOST_TO_NET_32(bind->ip);
    address.port = anyPort ? 0 : bind->port;
    if (enet_initialize() != 0) throw std::runtime_error("ENet initialization failed");
    impl_->initialized = true;
    impl_->identity = std::move(identity);
    if (hosting && impl_->identity.syncData) impl_->hostFiles = files;
    if (impl_->identity.syncData) impl_->transfer = std::make_unique<SimTransfer>(hosting, std::move(files), std::move(cacheBase));
    impl_->setup.hosting = hosting;
    impl_->wantConnect = !hosting;
    impl_->start(&address, nullptr, true);
}
void Session::Impl::connectTo(const ENetAddress& address) {
    peer = enet_host_connect(host, &address, 2, version);
    if (!peer) throw std::runtime_error("ENet connect failed");
    enet_peer_timeout(peer, 8, timeouts.minimum, timeouts.maximum);
    enet_peer_ping_interval(peer, (std::max)(1u, (std::min)(250u, timeouts.minimum / 2)));
}
void Session::Impl::start(ENetAddress* bind, ENetAddress* connect, bool meeting) {
    host = enet_host_create(bind, 1, 2, 0, 0);
    if (!host) throw std::runtime_error("ENet host creation failed");
    host->maximumPacketSize = maxPacketBytes + 96;
    host->maximumWaitingData = 8 * 1024 * 1024;
    if (meeting) {
        host->intercept = &Impl::intercept;
        host->sendCallback = &Impl::sendDatagram;
        host->sendContext = this;
    }
    if (connect) connectTo(*connect);
    worker = std::thread([s = this] {
        std::unique_lock lock(s->mutex);
        while (!s->stopping) {
            try { s->service(lock); }
            catch (const std::exception& error) { s->fail(error.what()); }
            s->wake.wait_for(lock, std::chrono::milliseconds(5), [s] { return s->stopping; });
        }
    });
}
void Session::Impl::natPump() {
    if (resolving) {
        auto shared = resolving;
        std::lock_guard lock(shared->mutex);
        for (std::size_t i = 0; i < 2; ++i)
            if (shared->found[i].port) nat.setStunServer(i, std::exchange(shared->found[i], Endpoint{}), enet_time_get());
        if (shared->done == 2) resolving.reset();
    }
    if (nat.route && turnServer.port) nat.route->server(turnServer);
    for (const auto& datagram : nat.step(enet_time_get())) rawSend(host, datagram);
    if (nat.route && nat.route->failed()) {
        // A relay allocation cannot be replaced by a resume over the original route: its own reason ends the match.
        if (signedLink || nat.route->connectedAlready()) fail(nat.route->reason());
        else if (halfOpenVisitor()) enet_peer_reset(&host->peers[0]);
        return;
    }
    if (nat.route && nat.route->route() == RelayPath::Route::Relay) host->mtu = relayMtu;   // before ENet connects: the smaller of the two is used
    if (wantConnect && !peer) {
        std::optional<Endpoint> reached;
        if (nat.route) {
            if (nat.route->ready()) reached = nat.route->target();
        } else if (const auto* meeting = nat.meeting(); meeting && meeting->reached()) {
            reached = *meeting->reached();
        }
        if (reached) {
            wantConnect = false;
            ENetAddress to{ENET_HOST_TO_NET_32(reached->ip), reached->port};
            connectTo(to);
        }
    }
}
namespace {
// The address of the adapter the system would send to the internet from (a connected UDP socket sends nothing), "" when unknown.
std::string defaultRouteAddress() {
    std::string out;
    const ENetSocket probe = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (probe == ENET_SOCKET_NULL) return out;
    ENetAddress outside{ENET_HOST_TO_NET_32(0x08080808u), 53}, mine{};
    if (enet_socket_connect(probe, &outside) == 0 && enet_socket_get_address(probe, &mine) == 0 && mine.host != 0)
        out = endpointText(Endpoint{ENET_NET_TO_HOST_32(mine.host), 0});
    enet_socket_destroy(probe);
    return out.substr(0, out.find(':'));
}
}
void Session::natStart(std::vector<std::string> stunServers, bool routerPort) {
    auto addresses = lanAddresses();   // a name lookup: before the lock
    // Only four go to the list service: the adapter of the default route must be among them, and moves only when it would be cut.
    if (const auto first = defaultRouteAddress(); !first.empty())
        if (const auto at = std::ranges::find(addresses, first); at != addresses.end() && at - addresses.begin() >= 4) std::rotate(addresses.begin(), at, at + 1);
    std::lock_guard lock(impl_->mutex);
    if (!impl_->host || impl_->resolving || impl_->nat.stun()) return;
    if (stunServers.size() != 2) stunServers = {"stun.cloudflare.com:3478", "stun.l.google.com:19302"};
    auto shared = std::make_shared<Impl::Resolving>();
    impl_->nat.startStun({}, {}, enet_time_get(), std::random_device{}(), true);
    // Names are looked up off the worker: a DNS answer can take seconds. The thread owns its state and may outlive the session.
    for (std::size_t i = 0; i < 2; ++i) {
        std::thread([shared, server = stunServers[i], i] {
            auto found = parseEndpoint(server);
            const auto colon = server.rfind(':');
            if (!found && colon != std::string::npos) {
                ENetAddress address{};
                unsigned port = 0;
                const auto digits = std::string_view(server).substr(colon + 1);
                const bool numeric = std::from_chars(digits.data(), digits.data() + digits.size(), port).ec == std::errc{};
                if (numeric && port && port < 65536 && enet_address_set_host(&address, server.substr(0, colon).c_str()) == 0)
                    found = Endpoint{ENET_NET_TO_HOST_32(address.host), static_cast<std::uint16_t>(port)};
            }
            std::lock_guard lock(shared->mutex);
            if (found) shared->found[i] = *found;
            ++shared->done;
        }).detach();
    }
    impl_->resolving = shared;
    ENetAddress bound{};
    impl_->home.clear();
    if (enet_socket_get_address(impl_->host->socket, &bound) == 0 && bound.port) {
        for (const auto& address : addresses) impl_->home.push_back(address + ":" + std::to_string(bound.port));
        if (routerPort) impl_->mapper.start(static_cast<std::uint16_t>(bound.port));
    }
}
Session::NatReport Session::natReport() const {
    std::lock_guard lock(impl_->mutex);
    NatReport report;
    report.router = impl_->mapper.state();
    report.routerPort = impl_->mapper.externalPort();
    report.home = impl_->home;
    if (const auto* stun = impl_->nat.stun()) {
        report.stunDone = stun->state() != StunProbe::State::Asking;
        if (const auto endpoint = stun->publicEndpoint()) report.publicEndpoint = endpointText(*endpoint);
        report.symmetric = stun->symmetric();
        report.reason = stun->reason();
        report.stunAnswers = stun->answers();
        report.lookingUp = stun->lookingUp();
    }
    return report;
}
void Session::meet(std::uint64_t number, std::vector<std::string> partnerAddresses) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->host) return;
    std::vector<Endpoint> partner;
    for (const auto& text : partnerAddresses) {
        const auto endpoint = parseEndpoint(text);
        if (endpoint && std::find(partner.begin(), partner.end(), *endpoint) == partner.end()) partner.push_back(*endpoint);
    }
    impl_->nat.startMeeting(number, std::move(partner), enet_time_get());
}
void Session::meetWithRelay(std::uint64_t number, std::vector<std::string> partnerAddresses, bool forceRelay) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->host || partnerAddresses.empty()) return;
    // The list service gives the publicly seen address last.
    const auto advertised = parseEndpoint(partnerAddresses.back());
    if (!advertised) return;
    std::vector<Endpoint> partner;
    for (const auto& text : partnerAddresses) {
        const auto endpoint = parseEndpoint(text);
        if (endpoint && std::find(partner.begin(), partner.end(), *endpoint) == partner.end()) partner.push_back(*endpoint);
    }
    auto route = std::make_shared<RelayPath>(impl_->setup.hosting, number, std::move(partner), *advertised, enet_time_get(), forceRelay, impl_->nat.localSymmetric());
    if (impl_->turnServer.port) route->server(impl_->turnServer);
    impl_->host->mtu = ENET_HOST_DEFAULT_MTU;
    impl_->nat.startRoute(std::move(route));
}
void Session::configureRelay(TurnCredentials credentials, std::string_view offeredAddress) {
    std::lock_guard lock(impl_->mutex);
    auto& route = impl_->nat.route;
    if (!route || route->failed()) return;
    if (credentials.valid()) route->credentials(std::move(credentials));
    if (!offeredAddress.empty())
        if (const auto offer = parseEndpoint(offeredAddress)) route->offer(*offer);
}
void Session::relayServer(std::string_view address) {
    std::lock_guard lock(impl_->mutex);
    const auto server = parseEndpoint(address);
    if (!server) return;
    impl_->turnServer = *server;
    if (impl_->nat.route) impl_->nat.route->server(*server);   // the meeting may be running already: the name is looked up meanwhile
}
std::string Session::resolveIpv4(std::string_view name, std::uint16_t port) {
    ENetAddress address{};
    const std::string text(name);
    // Called before any Session is open (the guest lookup): Winsock has to be up for the name lookup; the count nests.
    if (text.empty() || enet_initialize() != 0) return {};
    const bool found = enet_address_set_host(&address, text.c_str()) == 0 && address.host;
    enet_deinitialize();
    if (!found) return {};
    return endpointText(Endpoint{ENET_NET_TO_HOST_32(address.host), port});
}
Session::MeetingReport Session::meetingReport() const {
    std::lock_guard lock(impl_->mutex);
    MeetingReport report;
    if (const auto& route = impl_->nat.route) {
        report.active = true;
        report.reason = route->reason();
        report.relayWanted = route->assistanceWanted(enet_time_get());
        report.relaySelected = route->route() == RelayPath::Route::Relay;
        report.relayCredentials = route->hasCredentials();
        report.relayOffer = route->hasOffer();
        report.turnFailure = route->turnFailure();
        report.turnFailureMs = route->turnFailureMs();
        if (const auto publish = route->publishable(); publish.port) report.relayAddress = endpointText(publish);
        if (route->failed()) {
            report.state = Meeting::State::Failed;
        } else if (route->connectedAlready()) {   // reached once ENet has connected: a lost last packet cannot close the lobby early
            report.state = Meeting::State::Reached;
            report.reached = endpointText(route->target());
        } else {
            report.state = Meeting::State::Probing;
        }
        return report;
    }
    if (const auto* meeting = impl_->nat.meeting()) {
        report.active = true;
        report.state = meeting->state();
        report.reason = meeting->reason();
        report.strangers = meeting->strangers();
        if (meeting->reached()) report.reached = endpointText(*meeting->reached());
    }
    return report;
}
void Session::natCancel(bool keepMapping) {
    std::lock_guard lock(impl_->mutex);
    // A relayed match that has connected keeps its way (and the allocation) when the match starts; otherwise the allocation is given back.
    auto route = impl_->nat.route;
    const bool retain = keepMapping && route && route->connectedAlready();
    if (route && !retain && impl_->host) {
        std::vector<Datagram> out;
        route->close(out);
        for (const auto& datagram : out) Impl::rawSend(impl_->host, datagram);
    }
    impl_->nat.cancel();
    if (retain) impl_->nat.route = std::move(route);
    impl_->wantConnect = false;
    impl_->resolving.reset();
    if (!keepMapping) impl_->mapper.stop(0);
}
void Session::Impl::service(std::unique_lock<std::mutex>& lock) {
    auto& s = *this;
    if (!s.host) return;
    struct Scope {
        Impl* previous;
        explicit Scope(Impl* now) : previous(serviced) { serviced = now; }
        ~Scope() { serviced = previous; }
    } scope(this);
    if (s.closing || !s.error.empty()) {
        if (!s.peer || s.peer->state == ENET_PEER_STATE_DISCONNECTED) return;
        ENetEvent closing{};
        for (unsigned count = 0; count < 128 && enet_host_service(s.host, &closing, 0) > 0; ++count)
            if (closing.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(closing.packet);
        if (std::chrono::steady_clock::now() >= s.teardownDeadline) enet_peer_reset(s.peer);
        enet_host_flush(s.host);
        return;
    }
    s.natPump();
    s.monitor(enet_time_get());
    if (!s.error.empty()) return;
    // A visitor that broke off inside ENet's own handshake never sent a goodbye the host can match (no peer id yet): its place
    // would be held for ENet's default 30 s. The lobby frees it after 5 s, as the resume path does after 3.
    if (!s.signedLink && s.halfOpenVisitor()) enet_peer_timeout(&s.host->peers[0], 8, 5000, 5000);
    ENetEvent event{};
    // Nonblocking, bounded work; frames and the owner desktop keep running during a stall.
    for (unsigned count = 0; count < 128; ++count) {
        const auto result = enet_host_service(s.host, &event, 0);
        if (result < 0) {
            if (s.signedLink) s.lose(enet_time_get());
            else s.fail("ENet service failed");
            break;
        }
        if (!result) break;
        if (event.type == ENET_EVENT_TYPE_CONNECT) {
            if (s.signedLink) { s.candidate(event.peer, event.data); continue; }
            if (s.setup.hosting && event.data != s.version) {
                // Repeated until the visitor answers, a single datagram can get lost. The host has one place, so not for long.
                enet_peer_timeout(event.peer, 8, 2000, 4000);
                enet_peer_disconnect(event.peer, s.version);
                s.refuse(refusalText(versionsDiffer(s.version, event.data), true));
                continue;
            }
            s.peer = event.peer;
            if (s.nat.route) s.nat.route->connected();
            s.visitorSince = s.progressAt = std::chrono::steady_clock::now();
            enet_peer_timeout(s.peer, 8, s.timeouts.minimum, s.timeouts.maximum);
            enet_peer_ping_interval(s.peer, (std::max)(1u, (std::min)(250u, s.timeouts.minimum / 2)));
            const auto packet = hello(s.identity, s.version);
            s.transmit(packet, Wire::Hello);
        } else if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            if (event.peer != s.peer) { enet_packet_destroy(event.packet); continue; }
            s.progressAt = std::chrono::steady_clock::now();
            const std::span<const std::uint8_t> frame(event.packet->data, event.packet->dataLength);
            auto type = frame.empty() ? Wire{} : static_cast<Wire>(frame[0]);
            auto packet = frame.empty() ? frame : frame.subspan(1);
            if (type == Wire::Signed) {
                if (!s.verified(packet)) {
                    enet_packet_destroy(event.packet);
                    if (!s.error.empty()) break;
                    continue;
                }
                type = Wire::Application;
            } else if (type == Wire::Secret && !s.setup.hosting && s.peerIdentity && !s.keyed &&
                       packet.size() == s.channel.secret.size()) {
                std::copy(packet.begin(), packet.end(), s.channel.secret.begin());
                s.keyed = true;
                enet_packet_destroy(event.packet);
                continue;
            } else if (type == Wire::Application && s.loadEpoch && s.peerLoadedEpoch == s.loadEpoch) {
                // Once the barrier is through, a record that is not signed is nobody's.
                enet_packet_destroy(event.packet);
                continue;
            }
            if (type == Wire::Sync && s.transferStarted && !s.transferReady) {
                    // The worker owns the unfinished transfer; publish readiness only after relocking.
                    save::Bytes reply;
                    lock.unlock();
                    try { reply = s.transfer->receive(packet); }
                    catch (...) { lock.lock(); enet_packet_destroy(event.packet); throw; }
                    lock.lock();
                    if (!s.transfer->error.empty()) s.fail(s.transfer->error);
                    else {
                        if (!reply.empty()) s.transmit(reply, Wire::Sync);
                        s.transferReady = s.transfer->ready;
                        if (s.transferReady) s.control(s.setup.begin(enet_time_get()));
                    }
            } else if (type == Wire::Hello && s.setup.phase == LinkSetup::Phase::Identity && !s.transferStarted) {
                    Identity accepted;
                    auto mismatch = checkHello(packet, s.identity, &accepted, s.version);
                    if (mismatch.empty()) {
                        s.peerIdentity = std::move(accepted);
                        s.refusal.clear();
                        if (s.setup.hosting) {
                            // Sent in clear on purpose: it keeps an outsider out of the resume (continuity of the same partner),
                            // it does not prove identity against somebody who watched this handshake.
                            turncrypto::randomBytes(s.channel.secret);
                            s.transmit(s.channel.secret, Wire::Secret);
                            s.keyed = true;
                        }
                    }
                    else s.refuse(refusalText(mismatch, s.setup.hosting));
                    if (!mismatch.empty() && s.setup.hosting) {
                        enet_peer_disconnect_later(s.peer, s.version);
                        s.peer = nullptr; // An incompatible visitor must not consume the host lobby.
                    } else if (!mismatch.empty()) s.fail(std::move(mismatch));
                    else if (s.transfer && (s.peerIdentity->capabilities.transfers & Capabilities::manifest)) {
                        s.transferStarted = true;
                        const auto first = s.transfer->begin();
                        if (!first.empty()) s.transmit(first, Wire::Sync);
                    } else s.control(s.setup.begin(enet_time_get()));
            } else if (type == Wire::Timing && s.setup.phase != LinkSetup::Phase::Identity && s.setup.phase != LinkSetup::Phase::Stopped) {
                save::Archive a(packet);
                LinkSetup::Control message;
                a(message.kind, message.value);
                if (!a.finish()) s.fail("MP malformed timing negotiation");
                else {
                    s.control(s.setup.receive(message, enet_time_get()));
                    if (!s.setup.error.empty()) s.fail(s.setup.error);
                }
            } else if (type == Wire::Loaded && s.setup.phase == LinkSetup::Phase::Ready) {
                save::Archive a(packet);
                std::uint32_t kind = 0, epoch = 0;
                a(kind, epoch);
                if (!a.finish() || kind != loadedMagic || !epoch || epoch > s.loadEpoch + 1) s.fail("MP invalid LOADED marker");
                else s.peerLoadedEpoch = epoch; // May arrive before the lobby main thread starts loading.
            } else if (type != Wire::Application || s.setup.phase != LinkSetup::Phase::Ready) s.fail("MP invalid message type for session phase");
            else if (packet.empty()) s.fail("MP empty packet");
            else if (packet.size() > maxPacketBytes) s.fail("MP packet exceeds limit");
            else if (s.received.size() >= maxQueuedPackets) s.fail("MP receive queue exceeds limit");
            else if (s.queuedBytes + packet.size() > 2 * maxPacketBytes) s.fail("MP receive queue exceeds limit");
            else { s.received.emplace_back(packet.begin(), packet.end()); s.queuedBytes += packet.size(); }
            enet_packet_destroy(event.packet);
            if (!s.error.empty()) break;
        } else if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
            if (event.peer != s.peer) continue;
            if (s.signedLink && !s.leaving && s.error.empty() && event.data == Session::closeLost) {   // a close code is the other game ending on purpose: it never comes back
                s.lose(enet_time_get());
                continue;
            }
            // The other loader can stall before the timing probes even start.
            if (event.data == Session::closeLoadStall && (s.transferReady || s.setup.phase == LinkSetup::Phase::Ready)) {
                s.peerCloseCode = event.data;
                s.fail(Session::loadStalled);
                break;
            }
            if (s.setup.hosting && s.setup.phase != LinkSetup::Phase::Ready && !(s.nat.meeting() && s.nat.meeting()->reached()) &&
                !(s.nat.route && s.nat.route->connectedAlready())) {
                // The visitor's game stopped before the match began (at hello, in the transfer or in timing): it refused
                // this host or cancelled, and only it knows why. The lobby stays open for the next visitor.
                if (event.data == 1) s.refuse("A player tried to join, but their game ended the connection. The message on their PC says why.");
                else if (event.data == Session::closeLeft) s.refuse("A player started to join, then cancelled. The place is free again.");
                s.dropVisitor();
                continue;
            }
            s.peerCloseCode = event.data;
            // Only a refusal at the door carries a version number; an ordinary end or failure has a close code or 0.
            if (!s.setup.hosting && s.setup.phase == LinkSetup::Phase::Identity && !s.transferStarted && !s.peerIdentity &&
                event.data >= firstVersionCode && event.data != s.version) {
                s.refuse(versionsDiffer(s.version, event.data));
                s.fail(s.refusal); break;
            }
            s.fail("MP peer disconnected"); break;
        }
    }
    if (s.error.empty() && s.setup.hosting && s.peer && !s.peerIdentity && !s.transferStarted &&
        std::chrono::steady_clock::now() - s.visitorSince > std::chrono::milliseconds(s.timeouts.join)) {
        // A visitor that never said hello must not keep the host's only place; the host is told nothing.
        enet_peer_timeout(s.peer, 8, 2000, 4000);
        enet_peer_disconnect(s.peer, Session::closeLost);
        s.peer = nullptr;
    }
    if (s.peer && (s.peer->reliableDataInTransit > 0 || enet_list_size(&s.peer->outgoingSendReliableCommands) > 0))
        s.progressAt = std::chrono::steady_clock::now();   // file data still drains to the guest (keep-alive pings carry no data bytes)
    // Only in Identity (hello accepted, transfer running): later phases move with the visitor's frames, which stop while it loads.
    if (s.error.empty() && s.setup.hosting && s.peer && s.setup.phase == LinkSetup::Phase::Identity &&
        std::chrono::steady_clock::now() - s.progressAt > Impl::visitorIdle) {
        // A visitor that stops answering (no transfer or timing step) must not hold the only place for the join limit.
        enet_peer_timeout(s.peer, 8, 2000, 4000);
        enet_peer_disconnect(s.peer, Session::closeLost);
        s.dropVisitor();
    }
    if (s.error.empty() && s.peer && s.transferStarted && !s.transferReady) {
        // Bound the queued bulk window; ENet handles retransmission and congestion control.
        while (enet_list_size(&s.peer->outgoingCommands) +
                enet_list_size(&s.peer->outgoingSendReliableCommands) +
                enet_list_size(&s.peer->sentReliableCommands) < 2048) {
            const auto chunk = s.transfer->stream();
            if (chunk.empty()) break;
            s.progressAt = std::chrono::steady_clock::now();   // the guest answers once per file; the host's own streaming is progress
            s.transmit(chunk, Wire::Sync);
        }
    }
    // The main thread cannot time out its own synchronous load. Start only after
    // transfer, never while waiting for a visitor or for Ready in an idle lobby.
    const bool mounting = s.transferReady && !s.matchMounted;
    const bool loading = s.loadEpoch && !s.localLoaded && (!s.transfer || s.transferReady);
    if (s.error.empty() && s.peer && (mounting || loading)) {
        const auto now = std::chrono::steady_clock::now();
        if (s.loadProgress == std::chrono::steady_clock::time_point{}) s.loadProgress = now;
        if (now - s.loadProgress >= std::chrono::milliseconds(s.timeouts.loadIdle)) {
            s.fail(Session::loadStalled, Session::closeLoadStall);
            std::fprintf(stderr, "Multiplayer stopped: %s\n", Session::loadStalled);
#if defined(_WIN32) && !defined(MC2_NET_RUNTIME_TESTS)
            if (!gate::isSet<"MC2_SMOKE_MODE">() && !gate::isSet<"MC2_HEARTBEAT">() &&
                !gate::get<"MC2_WINDOW_OFFSCREEN">() && !gate::isSet<"MC2_NO_LAUNCHER">())
                platform::PostStallNotice(Session::loadStalled);
#endif
        }
    }
    if (s.error.empty() && s.setup.phase == LinkSetup::Phase::Ready && s.loadEpoch) {
        if (s.localLoaded && !s.loadedSent) {
            save::Archive a;
            auto kind = loadedMagic;
            a(kind, s.loadEpoch);
            s.transmit(a.bytes(), Wire::Loaded);
            s.loadedSent = true;
        }
        if (s.loaded() && !s.missionTransportReady) s.enterMission();
    }
    enet_host_flush(s.host);
}
std::vector<save::Bytes> Session::pump() {
    auto& s = *impl_;
    std::lock_guard lock(s.mutex);
    // Timing still measures real main-thread frames, not the worker's polling cadence.
    if (s.host && s.error.empty()) s.control(s.setup.frame(enet_time_get()));
    std::vector<save::Bytes> received;
    received.swap(s.received);
    s.queuedBytes = 0;
    s.markerPending = false;   // the replacement is handed over: what the game sends from now on is for the new link
    return received;
}
void Session::send(std::span<const std::uint8_t> packet) {
    auto& s = *impl_;
    std::lock_guard lock(s.mutex);
    if (!s.error.empty()) return;
    if (s.setup.phase != LinkSetup::Phase::Ready) { s.fail("MP session is not connected"); return; }
    if (packet.empty() || packet.size() > maxPacketBytes) { s.fail("invalid MP packet size"); return; }
    s.enterMission();   // connected() turns true before the worker's next round: the first record already goes out signed
    if (!s.error.empty()) return;
    if (s.signedLink) {
        if (Impl::endRecord(packet)) s.terminalSent = true;
        // Not on a lost link, nor before the game took the replacement over: the sender's own history sends it again after the proof.
        if (s.probing || s.markerPending || s.leaving) return;
        s.secure(Kind::Data, packet);
    } else s.transmit(packet);
    enet_host_flush(s.host);
}
Session::Recovery Session::recovery() const {
    std::lock_guard lock(impl_->mutex);
    const auto& s = *impl_;
    const bool open = s.gap.active && !s.gap.expired && s.error.empty();
    return {open ? (std::max)(1u, s.gap.left(enet_time_get())) : 0u, s.probing ? 0u : s.gap.attempt, s.gap.expired,
        !s.terminalSent || s.terminalAcked};
}
void Session::recovered(unsigned attempt) {
    std::lock_guard lock(impl_->mutex);
    auto& s = *impl_;
    if (s.gap.active && !s.probing && s.gap.attempt == attempt) s.gap.active = false;
}
void Session::useProtocol(std::uint32_t version) { std::lock_guard lock(impl_->mutex); impl_->version = version; }
std::optional<Session::Refusal> Session::lastRefusal() const {
    std::lock_guard lock(impl_->mutex);
    if (impl_->refusal.empty()) return {};
    return Refusal{impl_->refusal, impl_->refusals};
}
bool Session::connected() const { std::lock_guard lock(impl_->mutex); return impl_->setup.phase == LinkSetup::Phase::Ready && impl_->loaded(); }
bool Session::dataReady() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->transferReady && impl_->error.empty();
}
std::optional<Identity> Session::peerIdentity() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->peerIdentity;
}
// transferReady is published under the mutex after the worker relocks; transfer->ready is written while the
// worker has the lock released, so only the published flag may gate a reader of transfer->files.
SimFiles Session::matchFiles() const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->transfer || !impl_->transferReady) throw std::runtime_error("simulation data not ready");
    if (impl_->matchMounted) throw std::runtime_error("simulation data already mounted");
    return impl_->transfer->readFiles();
}
save::Digest Session::mountMatchData() {
    if (const auto digest = tryMountMatchData()) return *digest;
    throw std::runtime_error("simulation data not ready");
}
void Session::setLocalKeys(std::set<std::string> keys) {
    std::lock_guard lock(impl_->mutex);
    impl_->localKeys = std::move(keys);
}
std::optional<save::Digest> Session::tryMountMatchData() {
    std::unique_lock lock(impl_->mutex);
    if (!impl_->transfer || !impl_->transferReady) return std::nullopt;
    return impl_->mountLocked(lock);
}
save::Digest Session::Impl::mountLocked(std::unique_lock<std::mutex>& lock) {
    auto& transfer = *this->transfer;
    // Idempotent: a second mount must not replace the mounted data with the moved-from (empty) file map.
    if (!matchMounted) {
        // Check downloads before publication and again on each subsequent VFS open.
        // A published guest transfer is immutable until mount. Only a host can
        // restart one, and hosts have no disk files. Keep ENet alive during reads.
        if (!setup.hosting) {
            lock.unlock();
            transfer.verifyCache([this] {
                std::lock_guard guard(mutex);
                if (!error.empty()) throw std::runtime_error(error);
                loadProgress = std::chrono::steady_clock::now();
            });
            lock.lock();
            if (!error.empty()) throw std::runtime_error(error);
            if (matchMounted) return transfer.contentHash;
        }
        vfs::MatchOpenVerifier verify;
        vfs::MatchDiskLookup onDisk;
        if (!transfer.cacheRoot.empty()) {
            auto digests = std::make_shared<const std::map<std::string, save::Digest>>(transfer.verifiedDigests());
            onDisk = [digests](const std::string& name) { return digests->contains(name); };
            verify = [digests](std::string_view name, int fd) {
                const auto expected = digests->find(std::string(name));
                if (expected == digests->end()) return false;
                save::Sha256 hash;
                std::vector<std::uint8_t> chunk(1u << 20);
                for (;;) {
                    const auto got = mc2::platform::ReadLooseDescriptor(fd, chunk.data(), chunk.size());
                    if (got < 0) break;
                    if (got == 0) {
                        if (const auto& [digestName, want] = *expected; hash.finish() == want) { mc2::platform::SeekLooseFile(fd, 0, 0); return true; }
                        break;
                    }
                    hash.update({chunk.data(), static_cast<std::size_t>(got)});
                }
                std::fprintf(stderr, "Multiplayer stopped: match cache file changed after verification: %.*s\n", static_cast<int>(name.size()), name.data());
                return false;
            };
        }
        vfs::setMatchData(std::move(transfer.files), simDataPath, localSimAsset, transfer.cacheRoot, transfer.cacheLease,
                          std::move(verify), std::move(onDisk), localKeys);
        matchMounted = true;
        loadProgress = std::chrono::steady_clock::now();
    }
    return transfer.contentHash;
}
std::string Session::localEndpoint() const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->host || !impl_->setup.hosting) return {};
    char ip[64]{};
    if (enet_address_get_host_ip(&impl_->host->address, ip, sizeof(ip)) != 0) return {};
    return std::string(ip) + ":" + std::to_string(impl_->host->address.port);
}
std::uint16_t Session::boundPort() const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->host) return 0;
    ENetAddress bound{};
    return enet_socket_get_address(impl_->host->socket, &bound) == 0 ? static_cast<std::uint16_t>(bound.port) : 0;
}
Session::LoadSnapshot Session::loadSnapshot() const {
    std::lock_guard lock(impl_->mutex);
    return {impl_->setup.phase == LinkSetup::Phase::Ready, impl_->localLoaded,
        impl_->loadedSent, impl_->loadEpoch, impl_->peerLoadedEpoch};
}
void Session::missionLoading(bool loading) {
    std::lock_guard lock(impl_->mutex);
    if (loading) {
        impl_->loadProgress = {};
        impl_->roomDone = impl_->roomWanted = impl_->roomSent = impl_->peerRoom = false;
        ++impl_->loadEpoch;
        impl_->gap = {};
        impl_->signedLink = impl_->probing = impl_->leaving = impl_->markerPending = false;
        impl_->terminalSent = impl_->terminalAcked = false;
        impl_->localLoaded = impl_->loadedSent = impl_->missionTransportReady = false;
    } else impl_->localLoaded = true;
}
void Session::resultReady() {
    std::lock_guard lock(impl_->mutex);
    impl_->gap.atResult = true;
}
void Session::leaveMission() {
    std::lock_guard lock(impl_->mutex);
    auto& s = *impl_;
    if (!s.signedLink || !s.error.empty() || s.roomDone) return;
    s.roomWanted = true;
    s.sendRoom();
    enet_host_flush(s.host);
}
bool Session::inRoom() const { std::lock_guard lock(impl_->mutex); return impl_->roomDone && impl_->error.empty(); }
void Session::loadCheckpoint() {
    std::lock_guard lock(impl_->mutex);
    impl_->loadProgress = std::chrono::steady_clock::now();
}
std::uint32_t Session::inputDelay() const { std::lock_guard lock(impl_->mutex); return impl_->setup.delay; }
std::uint32_t Session::rtt() const { std::lock_guard lock(impl_->mutex); return impl_->peer ? impl_->peer->roundTripTime : 0; }
std::uint32_t Session::jitter() const { std::lock_guard lock(impl_->mutex); return impl_->peer ? impl_->peer->roundTripTimeVariance : 0; }
std::uint32_t Session::measuredRtt() const { std::lock_guard lock(impl_->mutex); return impl_->setup.rtt; }
std::uint32_t Session::measuredJitter() const { std::lock_guard lock(impl_->mutex); return impl_->setup.jitter; }
std::string Session::error() const { std::lock_guard lock(impl_->mutex); return impl_->error; }
void Session::closeWith(std::uint32_t code) {
    auto& s = *impl_;
    std::lock_guard lock(s.mutex);
    s.closeCode = code;
    s.leaving = true;
    if (s.signedLink && !s.probing && s.peer && s.error.empty()) {
        if (code == closeLeft || code == closeDesync) s.secure(code == closeLeft ? Kind::Leave : Kind::Desync);
        else { save::Archive a; a(code); s.secure(Kind::Close, a.bytes()); }
        enet_host_flush(s.host);
    }
}
std::uint32_t Session::peerCloseCode() const { std::lock_guard lock(impl_->mutex); return impl_->peerCloseCode; }
bool Session::transportClosed() const {
    std::lock_guard lock(impl_->mutex);
    return !impl_->peer || impl_->peer->state == ENET_PEER_STATE_DISCONNECTED;
}
}
