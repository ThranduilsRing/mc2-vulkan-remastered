#include "session.h"
#include "sim_code_identity.h"
#include "Gates/gate_cold.h"
#include "Gates/gate_row.h"
#include "../../mclib/vfs.h"
#include "Platform/Network.hpp"
#include "Platform/Process.hpp"
#include "Platform/NativeFile.hpp"
#include <filesystem>
#include <fstream>
#include <enet/enet.h>
#include <cerrno>
#include <charconv>
#include <cstdlib>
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
enum class Wire : std::uint8_t { Hello = 1, Sync, Timing, Loaded, Application };
}
std::vector<std::string> lanAddresses() {
    auto result = platform::LocalIpv4Addresses();
    for (auto& address : platform::LocalIpv6Addresses())
        if (std::ranges::find(result, address) == result.end()) result.push_back(std::move(address));
    return result;
}
std::string allInterfacesEndpoint(std::string_view endpoint) {
    std::string port = "23460";
    std::string_view candidate;
    bool found = false;
    if (!endpoint.empty() && endpoint.front() == '[') {
        const auto close = endpoint.find(']');
        if (close != std::string_view::npos && close + 1 < endpoint.size() && endpoint[close + 1] == ':') {
            candidate = endpoint.substr(close + 2);
            found = true;
        }
    } else if (const auto colon = endpoint.rfind(':'); colon != std::string_view::npos && endpoint.find(':') == colon) {
        candidate = endpoint.substr(colon + 1);
        found = true;
    }
    if (found && !candidate.empty() && candidate.size() <= 5 &&
        std::ranges::all_of(candidate, [](char c) { return c >= '0' && c <= '9'; })) {
        unsigned value = 0;
        const auto parsed = std::from_chars(candidate.data(), candidate.data() + candidate.size(), value);
        if (parsed.ec == std::errc{} && parsed.ptr == candidate.data() + candidate.size() && value && value <= 65535)
            port.assign(candidate);
    }
    return "0.0.0.0:" + port;
}
namespace {
constexpr auto invalidEndpointText = "invalid MP endpoint (numeric IP, IPv4:port, [IPv6]:port or PC name:port required)";
bool parsePortText(std::string_view text, unsigned& port, bool allowZero) {
    if (text.empty()) return false;
    unsigned value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || value > 65535 || (!allowZero && !value))
        return false;
    port = value;
    return true;
}
// Numeric IPv4 or IPv6 (bracketed when a port follows); unspecified addresses are returned as-is for the caller to judge.
std::optional<ENetAddress> numericEndpoint(std::string_view text, unsigned defaultPort, bool allowZeroPort) {
    if (text.empty() || text.find('\0') != std::string_view::npos) return std::nullopt;
    const bool bracketed = text.front() == '[';
    auto ip = text;
    std::string_view suffix{};
    if (bracketed) {
        const auto end = text.find(']');
        if (end == std::string_view::npos) return std::nullopt;
        ip = text.substr(1, end - 1);
        suffix = text.substr(end + 1);
        if (!suffix.empty() && suffix.front() != ':') return std::nullopt;
    } else if (const auto colon = text.find(':'); colon != std::string_view::npos && colon == text.rfind(':')) {
        ip = text.substr(0, colon);
        suffix = text.substr(colon);
    }
    if (ip.empty() || ip.size() >= ENET_ADDRESS_MAX_LENGTH) return std::nullopt;
    ENetAddress address{};
    if (enet_address_set_host_ip(&address, std::string(ip).c_str()) != 0) return std::nullopt;
    if (bracketed && address.type != ENET_ADDRESS_TYPE_IPV6) return std::nullopt;
    const bool wasV6 = address.type == ENET_ADDRESS_TYPE_IPV6;
    enet_address_unmap_ipv4(&address);
    if (wasV6 && address.type == ENET_ADDRESS_TYPE_IPV4 && enet_address_is_any(&address)) return std::nullopt;
    unsigned port = defaultPort;
    if (!suffix.empty() && !parsePortText(suffix.substr(1), port, allowZeroPort)) return std::nullopt;
    address.port = static_cast<enet_uint16>(port);
    return address;
}
// A PC name for a joining guest, resolved with both families in the system's order.
std::optional<ENetAddress> hostEndpoint(std::string_view text, unsigned defaultPort) {
    if (text.empty() || text.find('\0') != std::string_view::npos || text.front() == '[') return std::nullopt;
    std::string_view name = text;
    unsigned port = defaultPort;
    if (const auto colon = text.find(':'); colon != std::string_view::npos) {
        if (text.find(':', colon + 1) != std::string_view::npos) return std::nullopt;
        name = text.substr(0, colon);
        if (!parsePortText(text.substr(colon + 1), port, false)) return std::nullopt;
    }
    if (name.empty()) return std::nullopt;
    ENetAddress address{};
    address.port = static_cast<enet_uint16>(port);
    if (enet_address_set_host(&address, ENET_ADDRESS_TYPE_ANY, std::string(name).c_str()) != 0) return std::nullopt;
    enet_address_unmap_ipv4(&address);
    if (enet_address_is_any(&address)) return std::nullopt;
    address.port = static_cast<enet_uint16>(port);
    return address;
}
Endpoint toEndpoint(const ENetAddress& source) {
    ENetAddress address = source;
    enet_address_unmap_ipv4(&address);
    Endpoint endpoint;
    endpoint.port = address.port;
    if (address.type == ENET_ADDRESS_TYPE_IPV4) {
        endpoint.ip = (static_cast<std::uint32_t>(address.host.v4[0]) << 24) |
            (static_cast<std::uint32_t>(address.host.v4[1]) << 16) |
            (static_cast<std::uint32_t>(address.host.v4[2]) << 8) | address.host.v4[3];
    } else if (address.type == ENET_ADDRESS_TYPE_IPV6) {
        endpoint.family = AddressFamily::IPv6;
        for (std::size_t i = 0; i < 8; ++i) {
            endpoint.address[i * 2] = static_cast<std::uint8_t>(address.host.v6[i] >> 8);
            endpoint.address[i * 2 + 1] = static_cast<std::uint8_t>(address.host.v6[i] & 0xff);
        }
    }
    return endpoint;
}
ENetAddress toEnet(const Endpoint& endpoint) {
    ENetAddress address{};
    address.port = endpoint.port;
    if (endpoint.family == AddressFamily::IPv4) {
        address.type = ENET_ADDRESS_TYPE_IPV4;
        address.host.v4[0] = static_cast<enet_uint8>(endpoint.ip >> 24);
        address.host.v4[1] = static_cast<enet_uint8>((endpoint.ip >> 16) & 0xff);
        address.host.v4[2] = static_cast<enet_uint8>((endpoint.ip >> 8) & 0xff);
        address.host.v4[3] = static_cast<enet_uint8>(endpoint.ip & 0xff);
    } else {
        address.type = ENET_ADDRESS_TYPE_IPV6;
        for (std::size_t i = 0; i < 8; ++i)
            address.host.v6[i] = static_cast<enet_uint16>((endpoint.address[i * 2] << 8) | endpoint.address[i * 2 + 1]);
    }
    return address;
}
bool ipv4StackAvailable() {
    ENetSocket probe = enet_socket_create(ENET_ADDRESS_TYPE_IPV4, ENET_SOCKET_TYPE_DATAGRAM);
    if (probe == ENET_SOCKET_NULL) return false;
    ENetAddress any{};
    enet_address_build_any(&any, ENET_ADDRESS_TYPE_IPV4);
    const bool ok = enet_socket_bind(probe, &any) == 0;
    enet_socket_destroy(probe);
    return ok;
}
constexpr std::uint32_t magic = 0x314e324d; // M2N1, little endian fields
constexpr std::uint32_t loadedMagic = 0x44414f4c; // LOAD, reserved transport control
void fields(save::Archive& a, std::uint32_t& tag, std::uint32_t& version, Identity& id) {
    a(tag, version, id.executable, id.content);
    std::vector<std::uint8_t> name(id.mission.begin(), id.mission.end());
    a.sequence(name, 128);
    if (a.reading()) id.mission.assign(name.begin(), name.end());
    a(id.roster, id.seed, id.syncData, id.difficulty, id.unlimitedAmmo);
    a.sequence(id.components, 256, [](save::Archive& archive, Identity::Component& component) {
        std::vector<std::uint8_t> name(component.name.begin(), component.name.end());
        archive.sequence(name, 128);
        if (archive.reading()) component.name.assign(name.begin(), name.end());
        archive(component.digest);
    });
}
}
std::string digestText(const save::Digest& digest) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    return result;
}
namespace {
constexpr std::string_view phongComponent = "option:CpuPhongRetire";
constexpr std::string_view buildMismatch = "simulation code version mismatch";
std::string phongMismatch(std::optional<bool> own, std::optional<bool> other) {
    const auto word = [](std::optional<bool> value) { return !value ? "not set" : *value ? "TRUE" : "FALSE"; };
    return std::string("CpuPhongRetire is ") + word(own) + " on this PC and " + word(other) +
        " on the other PC. Set the same value in options.cfg on both PCs, then restart the game.";
}
// Fixed words only: a host never shows text that a visitor sent.
std::string refusalText(std::string_view mismatch, std::uint32_t version, bool hosting) {
    std::string text(mismatch);
    if (mismatch.starts_with(buildMismatch))
        text = "The two players have different versions of the game (both have number " + std::to_string(version) +
            ", but not the same build). Install the same version on both PCs.";
    else if (hosting && !mismatch.starts_with("CpuPhongRetire ") && !mismatch.starts_with("The two players "))
        text = "The two games do not match.";
    return hosting ? "A player tried to join. " + text : text;
}
}
std::string versionsDiffer(std::uint32_t own, std::uint32_t other) {
    return "The two players have different versions of the game (this PC: " + std::to_string(own) + ", other PC: " +
        std::to_string(other) + "). Install the same version on both PCs.";
}
void setCpuPhongRetire(Identity& identity, bool value) {
    save::Digest digest{};
    digest[0] = value ? 1 : 0;
    const auto found = std::ranges::find(identity.components, phongComponent, &Identity::Component::name);
    if (found == identity.components.end()) identity.components.push_back({std::string(phongComponent), digest});
    else found->digest = digest;
}
std::optional<bool> cpuPhongRetire(const Identity& identity) {
    const auto found = std::ranges::find(identity.components, phongComponent, &Identity::Component::name);
    if (found == identity.components.end()) return {};
    return found->digest[0] != 0;
}
save::Bytes hello(const Identity& identity, std::uint32_t version) {
    save::Archive a;
    auto id = identity;
    auto tag = magic;
    fields(a, tag, version, id);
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
    fields(a, tag, version, remote);
    if (!a.finish() || tag != magic || remote.mission.empty()) return "malformed handshake";
    if (version == ownVersion && !validMatchSettings(remote.difficulty, remote.unlimitedAmmo)) return "malformed handshake (match settings)";
    if (version != ownVersion) return "protocol version mismatch";
    if (remote.executable != local.executable) return std::string(buildMismatch) + "; install a compatible simulation build";
    // Before the block below: the game always joins with syncData, which skips the other components.
    if (cpuPhongRetire(remote) != cpuPhongRetire(local)) return phongMismatch(cpuPhongRetire(local), cpuPhongRetire(remote));
    if (remote.syncData != local.syncData) return "simulation data sync capability mismatch";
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
    if (remote.mission != local.mission) return "mission mismatch";
    if (remote.seed != local.seed) return "seed mismatch";
    if (remote.roster != local.roster) return "MP roster mismatch"; // --mp-roster must match: it sets the initial mover population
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
save::Digest simCodeHash() {
    constexpr std::string_view version = MC2_SIM_CODE_HASH;
    save::Archive identity;
    save::Bytes source(version.begin(), version.end()); identity(source);
    for (const std::string_view name : {MC2_SIM_GATE_NAMES}) {
        const auto info = gate::lookupName(name);
        if (!info) throw std::runtime_error("unknown simulation gate");
        save::Bytes key(name.begin(), name.end()); identity(key);
        // Omit cache bookkeeping; retain the resolved value and classifications
        // used by presence/state/rule-override readers of the same gate.
        gate::detail::Slot& slot = *gate::detail::slotData()[info->index];
        auto value = gate::detail::load(slot) & ((1ull << 50) - 1); identity(value);
        if (info->kind == gate::Kind::String) {
            const auto text = gate::detail::strRead(slot);
            save::Bytes bytes(text.begin(), text.end()); identity(bytes);
        }
    }
    if (!identity.good()) throw std::runtime_error("simulation configuration exceeds identity limit");
    return save::sha256(identity.bytes());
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
                if (!missing) {
                    if (localSimAsset(name)) accepted_.emplace(name, std::move(bytes));
                    else {
                        const auto path = cacheFile(cacheRoot, name);
                        std::filesystem::create_directories(path.parent_path());
                        std::ofstream output(path, std::ios::binary); // path-audit: loose-only; private match cache
                        output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                        output.flush();
                        if (!output) { error = "cannot write match cache"; return {}; }
                        accepted_.emplace(name, save::Bytes{});
                        verifiedDigests_.emplace(name, entry.digest);
                    }
                }
                save::Bytes{}.swap(bytes);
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
void SimTransfer::verifyCache() const {
    // Streamed so a mount does not hold the whole sim set in memory twice.
    for (const auto& [name, bytes] : files) {
        if (cacheRoot.empty() || localSimAsset(name)) continue;
        const auto expected = verifiedDigests_.find(name);
        if (expected == verifiedDigests_.end()) throw std::runtime_error("match cache file was never verified: " + name);
        std::ifstream input(cacheFile(cacheRoot, name), std::ios::binary); // path-audit: loose-only; private match cache
        if (!input) throw std::runtime_error("cannot read match cache: " + name);
        save::Bytes data{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        const auto& [expectedName, expectedDigest] = *expected;
        if (save::sha256(data) != expectedDigest) throw std::runtime_error("match cache file changed after verification: " + name);
    }
}
SimFiles SimTransfer::readFiles() const {
    auto result = files;
    if (!cacheRoot.empty()) for (auto& [name, bytes] : result) {
        if (localSimAsset(name)) continue;
        std::ifstream input(cacheFile(cacheRoot, name), std::ios::binary | std::ios::ate); // path-audit: loose-only; private match cache
        if (!input || input.tellg() < 0 || input.tellg() > static_cast<std::streamoff>(save::maxFileBytes)) throw std::runtime_error("invalid match cache file");
        bytes.resize(static_cast<std::size_t>(input.tellg())); input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) throw std::runtime_error("cannot read match cache");
        // The cache is only trusted for what it held when it was verified.
        const auto expected = verifiedDigests_.find(name);
        if (expected == verifiedDigests_.end()) throw std::runtime_error("match cache file was never verified: " + name);
        const auto& [verifiedName, verifiedDigest] = *expected;
        if (save::sha256(bytes) != verifiedDigest) throw std::runtime_error("match cache file changed after verification: " + verifiedName);
    }
    return result;
}
bool LobbyState::isPacket(std::span<const std::uint8_t> packet) {
    return packet.size() >= 4 && packet[0] >= 1 && packet[0] <= 3 &&
        packet[1] == 'B' && packet[2] == 'O' && packet[3] == 'L';
}
save::Bytes LobbyState::offer() {
    if (!hosting) return {};
    save::Archive a;
    std::uint32_t kind = 0x4c4f4202;
    std::vector<std::uint8_t> name(mission.begin(), mission.end());
    a(kind); a.sequence(name, 32);
    offered = true;
    return a.bytes();
}
save::Bytes LobbyState::ready(bool value) {
    if (!offered || started || !error.empty()) return {};
    localReady = value;
    save::Archive a;
    std::uint32_t kind = 0x4c4f4201;
    a(kind, value);
    return a.bytes();
}
save::Bytes LobbyState::start() {
    if (!hosting || !canStart()) return {};
    started = true;
    save::Archive a;
    std::uint32_t kind = 0x4c4f4203;
    a(kind);
    return a.bytes();
}
void LobbyState::receive(std::span<const std::uint8_t> packet) {
    if (!error.empty()) return;
    save::Archive a(packet);
    std::uint32_t kind = 0;
    a(kind);
    if (kind == 0x4c4f4202 && !hosting && !offered) {
        std::vector<std::uint8_t> name;
        a.sequence(name, 32);
        const std::string selected(name.begin(), name.end());
        if (selected.size() != 6 || selected.substr(0, 4) != "mc2_" ||
            selected.substr(4) < "01" || selected.substr(4) > "24" ||
            selected.find_first_not_of("0123456789", 4) != selected.npos) a.reject("stock mission required");
        if (a.finish()) { mission = selected; offered = true; return; }
    } else if (kind == 0x4c4f4201 && offered) {
        bool value = false;
        a(value);
        if (a.finish()) { if (!started) peerReady = value; return; }
    } else if (kind == 0x4c4f4203 && !hosting && offered && peerReady && !started) {
        if (a.finish()) { started = true; return; }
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
    Identity identity;
    std::optional<Identity> peerIdentity;
    std::unique_ptr<SimTransfer> transfer;
    SimFiles hostFiles; // The host's files stay here: mounting moves them out of the transfer, a next visitor still needs them.
    bool transferStarted = false, transferReady = false, matchMounted = false, closing = false;
    std::string error;
    bool initialized = false;
    LinkSetup setup;
    Session::Timeouts timeouts;
    std::chrono::steady_clock::time_point teardownDeadline{}, visitorSince{}, progressAt{};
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
        transferStarted = transferReady = false;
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
    enum class SocketMode { V4Only, V6Only, Dual };
    SocketMode socketMode = SocketMode::V4Only;
    NatAgent nat;
    PortMapper mapper;
    bool wantConnect = false;   // a meeting guest: connect to the first address that answered
    bool noIpv4 = false;        // STUN and the router mapping run only over usable IPv4
    struct Resolving { std::mutex mutex; int done = 0; std::array<Endpoint, 2> found{}; };
    std::shared_ptr<Resolving> resolving;
    static inline thread_local Impl* serviced = nullptr;
    static int intercept(ENetHost* enet, ENetEvent*) {
        if (!serviced) return 0;
        const Endpoint from = toEndpoint(enet->receivedAddress);
        return serviced->nat.onPacket(from, {enet->receivedData, enet->receivedDataLength}) ? 1 : 0;
    }
    void natPump();
    bool openHost(ENetAddressType type, const ENetAddress* bind, bool meeting);
    bool openAnyHost(std::uint16_t port, bool meeting);
    void launchWorker();
    bool supports(ENetAddressType type) const {
        return socketMode == SocketMode::Dual ||
            (socketMode == SocketMode::V4Only && type == ENET_ADDRESS_TYPE_IPV4) ||
            (socketMode == SocketMode::V6Only && type == ENET_ADDRESS_TYPE_IPV6);
    }
    void connectTo(const ENetAddress& address);
    void service(std::unique_lock<std::mutex>& lock);
    save::Digest mountLocked(); // the caller holds the mutex and has checked transferReady
    ~Impl() {
        { std::lock_guard lock(mutex); stopping = true; }
        wake.notify_one();
        if (worker.joinable()) worker.join();
        mapper.stop();
        std::unique_lock lock(mutex);
        closing = true;
        teardownDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts.teardown);
        if (peer && peer->state != ENET_PEER_STATE_DISCONNECTED) enet_peer_disconnect_later(peer, closeCode);
        while (peer && peer->state != ENET_PEER_STATE_DISCONNECTED) {
            service(lock);
            if (peer->state != ENET_PEER_STATE_DISCONNECTED)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (host) enet_host_destroy(host);
        if (initialized) enet_deinitialize();
    }
    void fail(std::string message) {
        if (!error.empty()) return;
        error = std::move(message);
        setup.stop(error);
        teardownDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts.teardown);
        if (peer) { enet_peer_disconnect(peer, Session::closeFault); enet_host_flush(host); }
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
    // A guest may type a PC's name too; a host must bind a numeric address (or every interface).
    auto address = numericEndpoint(endpoint, 23460, false);
    if (!address && !hosting) address = hostEndpoint(endpoint, 23460);
    if (!address) throw std::runtime_error(invalidEndpointText);
    if (enet_address_is_any(&*address)) {
        if (!hosting) throw std::runtime_error(invalidEndpointText);
        // 0.0.0.0 and :: are the all-interfaces bind: one dual-stack socket, or a native family when that is unavailable.
        if (!impl_->openAnyHost(address->port, false)) throw std::runtime_error("ENet host creation failed");
        impl_->launchWorker();
        return;
    }
    if (!impl_->openHost(address->type, hosting ? &*address : nullptr, false))
        throw std::runtime_error("ENet host creation failed");
    if (!hosting) impl_->connectTo(*address);
    impl_->launchWorker();
}
void Session::openForMeeting(bool hosting, std::string_view bindEndpoint, Identity identity, SimFiles files, std::string cacheBase) {
    if (impl_->host) throw std::runtime_error("MP session already open");
    (void)hello(identity, impl_->version);
    if (enet_initialize() != 0) throw std::runtime_error("ENet initialization failed");
    impl_->initialized = true;
    const auto bind = numericEndpoint(bindEndpoint.empty() ? std::string_view("0.0.0.0:23460") : bindEndpoint, 23460, true);
    if (!bind) throw std::runtime_error("invalid MP endpoint (IP:port required)");
    impl_->identity = std::move(identity);
    if (hosting && impl_->identity.syncData) impl_->hostFiles = files;
    if (impl_->identity.syncData) impl_->transfer = std::make_unique<SimTransfer>(hosting, std::move(files), std::move(cacheBase));
    impl_->setup.hosting = hosting;
    impl_->wantConnect = !hosting;
    bool opened = false;
    if (enet_address_is_any(&*bind)) {
        if (bind->port) opened = impl_->openAnyHost(bind->port, true);
        else opened = impl_->openAnyHost(23460, true) || impl_->openAnyHost(0, true);
    } else {
        opened = impl_->openHost(bind->type, &*bind, true);
    }
    if (!opened) throw std::runtime_error("ENet host creation failed");
    impl_->launchWorker();
}
void Session::Impl::connectTo(const ENetAddress& address) {
    ENetAddress target = address;
    if (socketMode == SocketMode::Dual) {
        if (target.type == ENET_ADDRESS_TYPE_IPV4) enet_address_convert_ipv6(&target);
        else if (target.type != ENET_ADDRESS_TYPE_IPV6) throw std::runtime_error("ENet connect failed");
    } else if (!supports(target.type)) throw std::runtime_error("ENet connect failed");
    peer = enet_host_connect(host, &target, 2, version);
    if (!peer) throw std::runtime_error("ENet connect failed");
    enet_peer_timeout(peer, 8, timeouts.minimum, timeouts.maximum);
    enet_peer_ping_interval(peer, (std::max)(1u, (std::min)(250u, timeouts.minimum / 2)));
}
bool Session::Impl::openHost(ENetAddressType type, const ENetAddress* bind, bool meeting) {
    host = enet_host_create(type, bind, 1, 2, 0, 0);
    if (!host) return false;
    socketMode = type == ENET_ADDRESS_TYPE_ANY ? SocketMode::Dual
        : type == ENET_ADDRESS_TYPE_IPV4 ? SocketMode::V4Only : SocketMode::V6Only;
    host->maximumPacketSize = maxPacketBytes + 1;
    host->maximumWaitingData = 8 * 1024 * 1024;
    if (meeting) host->intercept = &Impl::intercept;
    return true;
}
bool Session::Impl::openAnyHost(std::uint16_t port, bool meeting) {
    ENetAddress v6any{};
    enet_address_build_any(&v6any, ENET_ADDRESS_TYPE_IPV6);
    v6any.port = port;
    if (openHost(ENET_ADDRESS_TYPE_ANY, &v6any, meeting)) return true;
    ENetAddress v4any{};
    enet_address_build_any(&v4any, ENET_ADDRESS_TYPE_IPV4);
    v4any.port = port;
    if (openHost(ENET_ADDRESS_TYPE_IPV4, &v4any, meeting)) return true;
    // A busy IPv4 port must fail as a busy port, not silently become an IPv6-only listener; only a missing IPv4 stack falls through.
    if (ipv4StackAvailable()) return false;
    enet_address_build_any(&v6any, ENET_ADDRESS_TYPE_IPV6);
    v6any.port = port;
    return openHost(ENET_ADDRESS_TYPE_IPV6, &v6any, meeting);
}
void Session::Impl::launchWorker() {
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
            if (shared->found[i].port) nat.setStunServer(i, std::exchange(shared->found[i], Endpoint{}));
        if (shared->done == 2) resolving.reset();
    }
    for (const auto& datagram : nat.step(enet_time_get())) {
        ENetAddress to = toEnet(datagram.to);
        if (!supports(to.type)) continue;
        if (socketMode == SocketMode::Dual && to.type == ENET_ADDRESS_TYPE_IPV4) enet_address_convert_ipv6(&to);
        ENetBuffer buffer;
        buffer.data = const_cast<std::uint8_t*>(datagram.bytes.data());
        buffer.dataLength = datagram.bytes.size();
        enet_socket_send(host->socket, &to, &buffer, 1);   // nonblocking; a lost datagram is the normal case
    }
    if (wantConnect && !peer) {
        if (const auto* meeting = nat.meeting(); meeting && meeting->reached()) {
            const auto reached = *meeting->reached();
            const ENetAddress to = toEnet(reached);
            if (supports(to.type)) {
                wantConnect = false;
                connectTo(to);
            }
        }
    }
}
void Session::natStart(std::vector<std::string> stunServers, bool routerPort) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->host || impl_->resolving || impl_->nat.stun() || impl_->noIpv4) return;
    if (stunServers.size() != 2) stunServers = {"stun.cloudflare.com:3478", "stun.l.google.com:19302"};
    if (impl_->socketMode == Impl::SocketMode::V6Only) {
        // STUN and the router mapping are IPv4 only: an IPv6-only socket keeps working without them.
        impl_->noIpv4 = true;
        return;
    }
    auto shared = std::make_shared<Impl::Resolving>();
    impl_->nat.startStun({}, {}, enet_time_get(), std::random_device{}());
    // Names are looked up off the worker: a DNS answer can take seconds. The thread owns its state and may outlive the session.
    for (std::size_t i = 0; i < 2; ++i) {
        std::thread([shared, server = stunServers[i], i] {
            std::optional<Endpoint> found;
            if (const auto parsed = parseEndpoint(server); parsed && parsed->family == AddressFamily::IPv4) found = *parsed;
            else if (!server.empty() && server.front() != '[') {
                const auto colon = server.rfind(':');
                if (colon != std::string::npos) {
                    ENetAddress address{};
                    unsigned port = 0;
                    const auto digits = std::string_view(server).substr(colon + 1);
                    const bool numeric = std::from_chars(digits.data(), digits.data() + digits.size(), port).ec == std::errc{};
                    if (numeric && port && port < 65536 && enet_address_set_host(&address, ENET_ADDRESS_TYPE_IPV4, server.substr(0, colon).c_str()) == 0) {
                        const Endpoint resolved = toEndpoint(address);
                        if (resolved.family == AddressFamily::IPv4) found = ipv4Endpoint(resolved.ip, static_cast<std::uint16_t>(port));
                    }
                }
            }
            std::lock_guard lock(shared->mutex);
            if (found) shared->found[i] = *found;
            ++shared->done;
        }).detach();
    }
    impl_->resolving = shared;
    if (routerPort) {
        ENetAddress bound{};
        if (enet_socket_get_address(impl_->host->socket, &bound) == 0 && bound.port) impl_->mapper.start(static_cast<std::uint16_t>(bound.port));
    }
}
Session::NatReport Session::natReport() const {
    std::lock_guard lock(impl_->mutex);
    NatReport report;
    if (impl_->noIpv4) {
        report.stunDone = true;
        report.reason = "No IPv4 network interface is available.";
        return report;
    }
    report.router = impl_->mapper.state();
    report.routerPort = impl_->mapper.externalPort();
    if (const auto* stun = impl_->nat.stun()) {
        report.stunDone = stun->state() != StunProbe::State::Asking;
        if (const auto endpoint = stun->publicEndpoint()) report.publicEndpoint = endpointText(*endpoint);
        report.symmetric = stun->symmetric();
        report.reason = stun->reason();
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
Session::MeetingReport Session::meetingReport() const {
    std::lock_guard lock(impl_->mutex);
    MeetingReport report;
    if (const auto* meeting = impl_->nat.meeting()) {
        report.active = true;
        report.state = meeting->state();
        report.reason = meeting->reason();
        if (meeting->reached()) report.reached = endpointText(*meeting->reached());
    }
    return report;
}
void Session::natCancel(bool keepMapping) {
    std::lock_guard lock(impl_->mutex);
    impl_->nat.cancel();
    impl_->wantConnect = false;
    impl_->resolving.reset();
    impl_->noIpv4 = false;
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
    ENetEvent event{};
    // Nonblocking, bounded work; frames and the owner desktop keep running during a stall.
    for (unsigned count = 0; count < 128; ++count) {
        const auto result = enet_host_service(s.host, &event, 0);
        if (result < 0) { s.fail("ENet service failed"); break; }
        if (!result) break;
        if (event.type == ENET_EVENT_TYPE_CONNECT) {
            if (s.setup.hosting && event.data != s.version) {
                // Repeated until the visitor answers, a single datagram can get lost. The host has one place, so not for long.
                enet_peer_timeout(event.peer, 8, 2000, 4000);
                enet_peer_disconnect(event.peer, s.version);
                s.refuse(refusalText(versionsDiffer(s.version, event.data), s.version, true));
                continue;
            }
            s.peer = event.peer;
            s.visitorSince = s.progressAt = std::chrono::steady_clock::now();
            enet_peer_timeout(s.peer, 8, s.timeouts.minimum, s.timeouts.maximum);
            enet_peer_ping_interval(s.peer, (std::max)(1u, (std::min)(250u, s.timeouts.minimum / 2)));
            const auto packet = hello(s.identity, s.version);
            s.transmit(packet, Wire::Hello);
        } else if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            if (event.peer != s.peer) { enet_packet_destroy(event.packet); continue; }
            s.progressAt = std::chrono::steady_clock::now();
            const std::span<const std::uint8_t> frame(event.packet->data, event.packet->dataLength);
            const auto type = frame.empty() ? Wire{} : static_cast<Wire>(frame[0]);
            const auto packet = frame.empty() ? frame : frame.subspan(1);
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
                    if (mismatch.empty()) { s.peerIdentity = std::move(accepted); s.refusal.clear(); }
                    else s.refuse(refusalText(mismatch, s.version, s.setup.hosting));
                    if (!mismatch.empty() && s.setup.hosting) {
                        enet_peer_disconnect_later(s.peer, s.version);
                        s.peer = nullptr; // An incompatible visitor must not consume the host lobby.
                    } else if (!mismatch.empty()) s.fail(std::move(mismatch));
                    else if (s.transfer) {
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
            if (s.setup.hosting && s.setup.phase != LinkSetup::Phase::Ready && !(s.nat.meeting() && s.nat.meeting()->reached())) {
                // The visitor's game stopped before the match began (at hello, in the transfer or in timing): it refused
                // this host or cancelled, and only it knows why. The lobby stays open for the next visitor.
                if (event.data == 1) s.refuse("A player tried to join, but their game ended the connection. The message on their PC says why.");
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
    if (s.error.empty() && s.setup.phase == LinkSetup::Phase::Ready && s.loadEpoch) {
        if (s.localLoaded && !s.loadedSent) {
            save::Archive a;
            auto kind = loadedMagic;
            a(kind, s.loadEpoch);
            s.transmit(a.bytes(), Wire::Loaded);
            s.loadedSent = true;
        }
        if (s.loaded() && !s.missionTransportReady) {
            s.missionTransportReady = true;
        }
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
    return received;
}
void Session::send(std::span<const std::uint8_t> packet) {
    auto& s = *impl_;
    std::lock_guard lock(s.mutex);
    if (!s.error.empty()) return;
    if (s.setup.phase != LinkSetup::Phase::Ready) { s.fail("MP session is not connected"); return; }
    if (packet.empty() || packet.size() > maxPacketBytes) { s.fail("invalid MP packet size"); return; }
    s.transmit(packet);
    enet_host_flush(s.host);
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
    std::lock_guard lock(impl_->mutex);
    if (!impl_->transfer || !impl_->transferReady) throw std::runtime_error("simulation data not ready");
    return impl_->mountLocked();
}
std::optional<save::Digest> Session::tryMountMatchData() {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->transfer || !impl_->transferReady) return std::nullopt;
    return impl_->mountLocked();
}
save::Digest Session::Impl::mountLocked() {
    auto& transfer = *this->transfer;
    // Idempotent: a second mount must not replace the mounted data with the moved-from (empty) file map.
    if (!matchMounted) {
        // The VFS serves these files from disk with no further check: re-hash them against the digests they were accepted with.
        transfer.verifyCache();
        vfs::MatchOpenVerifier verify;
        if (!transfer.cacheRoot.empty())   // disk cache: hash each file on the VFS open, not only at mount (the files stay writable by anyone)
            verify = [digests = std::make_shared<const std::map<std::string, save::Digest>>(transfer.verifiedDigests())](std::string_view name, int fd) {
                const auto expected = digests->find(std::string(name));
                if (expected == digests->end()) return true;   // a local-only asset: never cached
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
        vfs::setMatchData(std::move(transfer.files), simDataPath, localSimAsset, transfer.cacheRoot, transfer.cacheLease, std::move(verify));
        matchMounted = true;
    }
    return transfer.contentHash;
}
std::string Session::localEndpoint() const {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->host || !impl_->setup.hosting) return {};
    char ip[ENET_ADDRESS_MAX_LENGTH]{};
    if (enet_address_get_host_ip(&impl_->host->address, ip, sizeof(ip)) != 0) return {};
    if (impl_->host->address.type == ENET_ADDRESS_TYPE_IPV6)
        return "[" + std::string(ip) + "]:" + std::to_string(impl_->host->address.port);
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
        ++impl_->loadEpoch;
        impl_->localLoaded = impl_->loadedSent = impl_->missionTransportReady = false;
    } else impl_->localLoaded = true;
}
std::uint32_t Session::inputDelay() const { std::lock_guard lock(impl_->mutex); return impl_->setup.delay; }
std::uint32_t Session::rtt() const { std::lock_guard lock(impl_->mutex); return impl_->peer ? impl_->peer->roundTripTime : 0; }
std::uint32_t Session::jitter() const { std::lock_guard lock(impl_->mutex); return impl_->peer ? impl_->peer->roundTripTimeVariance : 0; }
std::uint32_t Session::measuredRtt() const { std::lock_guard lock(impl_->mutex); return impl_->setup.rtt; }
std::uint32_t Session::measuredJitter() const { std::lock_guard lock(impl_->mutex); return impl_->setup.jitter; }
std::string Session::error() const { std::lock_guard lock(impl_->mutex); return impl_->error; }
void Session::closeWith(std::uint32_t code) { std::lock_guard lock(impl_->mutex); impl_->closeCode = code; }
std::uint32_t Session::peerCloseCode() const { std::lock_guard lock(impl_->mutex); return impl_->peerCloseCode; }
bool Session::transportClosed() const {
    std::lock_guard lock(impl_->mutex);
    return !impl_->peer || impl_->peer->state == ENET_PEER_STATE_DISCONNECTED;
}
}
