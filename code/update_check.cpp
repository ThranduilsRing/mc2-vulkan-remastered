// The update notice's rules and its network thread. See update_check.h.
#include "update_check.h"
#include "save_archive.h"
#include "../tools/mc2_updater/shipped_copies.h"
#include "../3rdparty/include/nlohmann/json.hpp"
#include "../Gates/render_options_cfg.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <curl/curl.h>

namespace mc2::update {
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
bool digits(std::string_view s, std::size_t maxLen) {
    return !s.empty() && s.size() <= maxLen && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool isHex64(std::string_view s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); });
}
std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
std::FILE* openFile(const fs::path& path, bool append) {
#ifdef _WIN32
    return _wfopen(path.c_str(), append ? L"ab" : L"wb");   // the game folder may have a name outside the ANSI page
#else
    return std::fopen(path.c_str(), append ? "ab" : "wb");
#endif
}
bool endsWith(std::string_view s, std::string_view tail) { return s.size() >= tail.size() && s.substr(s.size() - tail.size()) == tail; }
bool hostAllowed(std::string_view host) {
    return host == "github.com" || endsWith(host, ".github.com") || host == "githubusercontent.com" || endsWith(host, ".githubusercontent.com");
}
// Nesting deeper than 16 is never a release answer: refused before the parser sees it (as code/net/lobby_client.cpp).
bool nestingOk(std::string_view s) {
    int depth = 0;
    bool inString = false, escape = false;
    for (char c : s) {
        if (inString) { if (escape) escape = false; else if (c == '\\') escape = true; else if (c == '"') inString = false; continue; }
        if (c == '"') inString = true;
        else if (c == '{' || c == '[') { if (++depth > 16) return false; }
        else if (c == '}' || c == ']') --depth;
    }
    return true;
}
}   // namespace

std::optional<Version> parseVersion(std::string_view text) {
    Version v;
    int* parts[3] = {&v.major, &v.minor, &v.patch};
    for (int k = 0; k < 3; ++k) {
        const auto dot = k < 2 ? text.find('.') : text.size();
        if (dot == std::string_view::npos) return std::nullopt;
        const auto part = text.substr(0, dot);
        if (!digits(part, 4) || (part.size() > 1 && part[0] == '0')) return std::nullopt;
        *parts[k] = std::stoi(std::string(part));
        text.remove_prefix(k < 2 ? dot + 1 : dot);
    }
    if (!text.empty()) return std::nullopt;
    return v;
}

std::optional<Version> tagVersion(std::string_view tag) {
    constexpr std::string_view prefix = "vulkan-";
    if (tag.substr(0, prefix.size()) != prefix) return std::nullopt;
    return parseVersion(tag.substr(prefix.size()));
}

std::string versionText(const Version& v) {
    return std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch);
}

Platform thisPlatform() {
#if defined(_WIN32)
    return Platform::Windows;
#elif defined(__APPLE__)
    return Platform::Mac;
#else
    return Platform::Linux;
#endif
}

std::vector<std::string> wantedFiles(Platform platform, const Version& v) {
    std::vector<std::string> out{"mc2-update-" + versionText(v) + ".zip"};
    if (platform == Platform::Linux) out.push_back("mc2-linux-x86_64.tar.gz");
    if (platform == Platform::Mac) out.push_back("mc2-macos-arm64.zip");
    return out;
}

bool allowedUrl(std::string_view url, bool devLocal) {
    bool https = true;
    if (url.substr(0, 8) == "https://") url.remove_prefix(8);
    else if (devLocal && url.substr(0, 7) == "http://") { https = false; url.remove_prefix(7); }
    else return false;
    const auto end = url.find_first_of("/?#");
    const std::string_view authority = url.substr(0, end);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
    if (std::any_of(url.begin(), url.end(), [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == '\\' || c == 0x7F; })) return false;
    const auto colon = authority.find(':');
    const std::string host = lower(std::string(authority.substr(0, colon)));
    const std::string_view port = colon == std::string_view::npos ? std::string_view() : authority.substr(colon + 1);
    if (!https) return host == "127.0.0.1" && digits(port, 5);
    if (!port.empty() && port != "443") return false;
    return hostAllowed(host);
}

std::uint64_t Release::totalBytes() const {
    std::uint64_t total = 0;
    for (const auto& f : files) total += f.size;
    return total;
}

std::optional<Release> parseRelease(std::string_view body, const Version& current, Platform platform, bool devLocal) {
    if (body.size() > maxReleaseBytes || !nestingOk(body)) return std::nullopt;
    const json doc = json::parse(body.begin(), body.end(), nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    const auto flag = [&](const char* key) { const auto it = doc.find(key); return it != doc.end() && it->is_boolean() && it->get<bool>(); };
    if (flag("draft") || flag("prerelease")) return std::nullopt;
    const auto tag = doc.find("tag_name");
    if (tag == doc.end() || !tag->is_string()) return std::nullopt;
    const auto version = tagVersion(tag->get_ref<const std::string&>());
    if (!version || !(*version > current)) return std::nullopt;
    const auto assets = doc.find("assets");
    if (assets == doc.end() || !assets->is_array() || assets->size() > 200) return std::nullopt;
    Release r;
    r.version = *version;
    r.page = std::string(releasesPage) + "/tag/vulkan-" + versionText(*version);
    auto names = wantedFiles(platform, *version);
    names.push_back(sumsName);
    for (const auto& name : names) {
        const json* found = nullptr;
        for (const auto& a : *assets) {
            if (!a.is_object()) return std::nullopt;
            const auto n = a.find("name");
            if (n == a.end() || !n->is_string() || n->get_ref<const std::string&>() != name) continue;
            if (found) return std::nullopt;   // the same name twice: which one is meant cannot be known
            found = &a;
        }
        if (!found) return std::nullopt;
        const auto url = found->find("browser_download_url");
        const auto size = found->find("size");
        if (url == found->end() || !url->is_string() || !allowedUrl(url->get_ref<const std::string&>(), devLocal)) return std::nullopt;
        if (size == found->end() || !size->is_number_unsigned()) return std::nullopt;
        const std::uint64_t bytes = size->get<std::uint64_t>();
        if (bytes == 0 || bytes > (name == sumsName ? maxSumsBytes : maxAssetBytes)) return std::nullopt;
        r.files.push_back({name, url->get<std::string>(), bytes});
    }
    return r;
}

std::optional<std::map<std::string, std::string>> parseSums(std::string_view text) {
    std::map<std::string, std::string> out;
    if (text.size() > maxSumsBytes) return std::nullopt;
    for (std::size_t pos = 0; pos < text.size();) {
        auto end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] == '#') continue;
        if (line.size() < 67 || !isHex64(line.substr(0, 64)) || line[64] != ' ' || (line[65] != ' ' && line[65] != '*')) return std::nullopt;
        const std::string name(line.substr(66));
        const std::string sum = lower(std::string(line.substr(0, 64)));
        if (name.empty() || name.find_first_of("/\\") != std::string::npos) return std::nullopt;
        const auto [it, added] = out.emplace(name, sum);
        if (!added && it->second != sum) return std::nullopt;
    }
    return out;
}

std::optional<long long> contentRangeStart(std::string_view line) {
    constexpr std::string_view key = "content-range: bytes ";
    if (line.size() <= key.size() || lower(std::string(line.substr(0, key.size()))) != key) return std::nullopt;
    const auto rest = line.substr(key.size());
    const auto dash = rest.find('-');
    if (dash == std::string_view::npos || !digits(rest.substr(0, dash), 18)) return std::nullopt;
    return std::stoll(std::string(rest.substr(0, dash)));
}

Resume resumeFrom(std::uint64_t have, std::uint64_t want) {
    if (have > want) return {0, true, false};
    if (have == want) return {want, false, true};
    return {have, false, false};
}

Answer resumeAnswer(int status, std::uint64_t from, std::uint64_t want) {
    if (status == 206) return from > 0 ? Answer::Append : Answer::Restart;
    if (status == 200) return Answer::Restart;
    if (status == 416 && from == want) return Answer::Complete;
    return Answer::Refuse;
}

std::uint64_t neededSpace(std::uint64_t downloadBytes, std::uint64_t heldBytes) { return 3 * downloadBytes + spareBytes - (std::min)(heldBytes, downloadBytes); }

std::string pathUtf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::vector<std::string> removeOnBadSum(const std::string& file, bool listFetchedNow) {
    if (listFetchedNow) return {sumsName, file};
    return {sumsName};
}

std::string hexDigest(const std::uint8_t* digest, std::size_t n) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < n; ++i) { out += hex[digest[i] >> 4]; out += hex[digest[i] & 15]; }
    return out;
}

std::string fileSha256(const fs::path& path, const std::atomic<bool>* cancel, std::atomic<std::uint64_t>* progress) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    save::Sha256 sha;
    std::vector<std::uint8_t> chunk(1 << 20);
    while (in) {
        if (cancel && cancel->load()) return {};
        in.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got) sha.update(std::span<const std::uint8_t>(chunk.data(), got));
        if (progress) progress->fetch_add(got);
    }
    if (in.bad()) return {};
    const auto d = sha.finish();
    return hexDigest(d.data(), d.size());
}

std::optional<std::string> readWholeFile(const fs::path& path) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text(static_cast<std::size_t>(size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (in.bad() || static_cast<std::size_t>(in.gcount()) != text.size()) return std::nullopt;
    return text;
}

std::optional<State> parseState(std::string_view text) {
    State s;
    const auto end = text.find('\n');
    std::string_view word = text.substr(0, end);
    if (!word.empty() && word.back() == '\r') word.remove_suffix(1);
    while (!word.empty() && word.back() == ' ') word.remove_suffix(1);
    if (word != "ready" && word != "applying" && word != "done" && word != "rolledback" && word != "failed") return std::nullopt;
    s.word = std::string(word);
    if (end != std::string_view::npos) {
        std::string_view reason = text.substr(end + 1);
        reason = reason.substr(0, reason.find('\n'));
        if (!reason.empty() && reason.back() == '\r') reason.remove_suffix(1);
        for (char c : reason.substr(0, 200)) if (static_cast<unsigned char>(c) >= 0x20) s.reason += c;
    }
    return s;
}

bool doneIsOurs(const State& s, const Version& running, bool ownFolderExists) {
    constexpr std::string_view prefix = "updated to ";
    if (s.word != "done" || !ownFolderExists) return false;
    return s.reason.rfind(prefix, 0) != 0 || s.reason.substr(prefix.size()) == versionText(running);
}

bool removedWhenDone(const std::string& name, bool folder, const Version& running) {
    if (!folder) return true;
    const auto v = parseVersion(name);
    return v && !(*v > running);
}

namespace {
bool sameFileBytes(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    if (!x.is_open() || !y.is_open()) return false;
    std::string bx(1 << 16, '\0'), by(1 << 16, '\0');
    while (x && y) {
        x.read(bx.data(), static_cast<std::streamsize>(bx.size()));
        y.read(by.data(), static_cast<std::streamsize>(by.size()));
        if (x.gcount() != y.gcount() || bx.compare(0, static_cast<std::size_t>(x.gcount()), by, 0, static_cast<std::size_t>(y.gcount())) != 0) return false;
    }
    return x.eof() && y.eof();
}
// "<name>.new" is 1, "<name>.new2" is 2...; 0 = not a leftover. `base` gets the name without the ending.
int leftoverNumber(const std::string& name, std::string& base) {
    const auto at = name.rfind(".new");
    if (at == std::string::npos || at == 0) return 0;
    const std::string tail = name.substr(at + 4);
    base = name.substr(0, at);
    if (tail.empty()) return 1;
    if (!digits(tail, 4) || tail[0] == '0' || tail == "1") return 0;
    return std::atoi(tail.c_str());
}
// `shipped`: the file in place must also be an untouched copy an earlier release shipped (settings and mod files, not our tree pack).
std::vector<std::string> repairLeftovers(const fs::path& game, const fs::path& pack, bool recursive, bool shipped) {
    std::vector<std::string> log;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(pack, ec))) return log;
    std::map<fs::path, std::map<int, fs::path>> found;   // base file -> number -> leftover
    const auto look = [&](const fs::directory_entry& entry) {
        std::error_code e2;
        const auto status = entry.symlink_status(e2);
        if (e2 || !fs::is_regular_file(status)) return;   // links and folders are never followed or touched
        std::string base;
        const int n = leftoverNumber(entry.path().filename().string(), base);
        if (!n) return;
        if (shipped && !mc2::updater::isFactoryName(lower(fs::relative(entry.path().parent_path() / base, game, e2).generic_string()))) return;
        found[entry.path().parent_path() / base][n] = entry.path();
    };
    if (recursive) {
        for (fs::recursive_directory_iterator it(pack, ec), end; !ec && it != end; it.increment(ec)) look(*it);
    } else {
        for (fs::directory_iterator it(pack, ec), end; !ec && it != end; it.increment(ec)) look(*it);
    }
    for (const auto& [target, leftovers] : found) {
        std::error_code relEc, targetEc, recordEc, e;   // one code per question
        const fs::path rel = fs::relative(target, game, relEc);
        const fs::path record = game / ".mc2-factory" / rel;
        const fs::path& newest = leftovers.rbegin()->second;
        const auto tstatus = fs::symlink_status(target, targetEc);
        const bool missing = tstatus.type() == fs::file_type::not_found;
        if (relEc || (targetEc && !missing)) { log.push_back("tree repair: " + target.generic_string() + " could not be asked about, left alone"); continue; }
        if (!missing && !fs::is_regular_file(tstatus)) { log.push_back("tree repair: " + rel.generic_string() + " is not a plain file, left alone"); continue; }
        if (missing && shipped) { log.push_back("settings repair: " + rel.generic_string() + " is missing, left alone"); continue; }   // only our own tree pack is put back
        const auto rstatus = fs::symlink_status(record, recordEc);
        if ((recordEc && rstatus.type() != fs::file_type::not_found) || !fs::is_regular_file(rstatus) || !sameFileBytes(newest, record)) {
            log.push_back("tree repair: " + rel.generic_string() + ": no factory record or other bytes, left alone");
            continue;
        }
        if (shipped && !mc2::updater::isShippedCopy(target, lower(rel.generic_string()))) {   // a file the player changed is never touched
            log.push_back("settings repair: " + rel.generic_string() + " is not a copy an earlier release shipped, left alone");
            continue;
        }
        std::vector<fs::path> same;   // leftovers that are only copies of the record or of the file about to be replaced
        for (const auto& [n, p] : leftovers)
            if (p != newest && (sameFileBytes(p, record) || (!missing && sameFileBytes(p, target)))) same.push_back(p);
        // Every check has passed: a read-only target gets its mark cleared, as the updater does, so the rename can replace it.
        const bool wasReadOnly = !missing && (fs::status(target, e).permissions() & fs::perms::owner_write) == fs::perms::none;
        if (wasReadOnly) fs::permissions(target, fs::perms::owner_write, fs::perm_options::add, e);
        e.clear();
        fs::rename(newest, target, e);   // one replacing rename, same folder
        if (e && wasReadOnly) { std::error_code back; fs::permissions(target, fs::perms::owner_write, fs::perm_options::remove, back); }   // stays as it was
        if (e) { log.push_back("tree repair: " + rel.generic_string() + " could not be replaced: " + e.message()); continue; }
        for (const auto& p : same) fs::remove(p, e);
    }
    return log;
}
}  // namespace

std::vector<std::string> repairOwnPackLeftovers(const fs::path& game) {
    return repairLeftovers(game, game / "mods" / "remastered-trees", true, false);
}

std::vector<std::string> repairSettingsLeftovers(const fs::path& game) {
    auto log = repairLeftovers(game, game, false, true);
    for (auto& line : repairLeftovers(game, game / "mods", true, true)) log.push_back(std::move(line));
    return log;
}

bool updateCheckOn(std::string_view optionsText) {
    const auto v = mc2::options::cfg::get(optionsText, "UpdateCheck");
    if (!v) return true;
    const std::string value = lower(*v);
    return !(value == "false" || value == "0");
}

bool checkAllowed(bool optionOn, bool smoke, bool scripted) { return optionOn && !smoke && !scripted; }

bool scriptedCheckAllowed(bool dev, std::string_view url) {
    return dev && url.substr(0, 7) == "http://" && allowedUrl(url, true);
}

std::vector<int> parsePids(std::string_view text) {
    std::vector<int> pids;
    while (!text.empty()) {
        const auto end = text.find_first_of("\r\n");
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.size() <= 9 && std::all_of(line.begin(), line.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            const int pid = std::atoi(std::string(line).c_str());
            if (pid > 0) pids.push_back(pid);
        }
    }
    return pids;
}

std::optional<State> settleApplying(bool helperAlive, bool swapPending, bool newVersionRuns) {
    if (helperAlive || swapPending) return std::nullopt;
    if (newVersionRuns) return State{"done", {}};
    return State{"failed", "The update was interrupted. Install it again."};
}

fs::path workRoot(const fs::path& game) { return game / ".mc2-update"; }
fs::path workFolder(const fs::path& game, const Version& v) { return workRoot(game) / versionText(v); }

std::string helperName(Platform platform) { return platform == Platform::Windows ? "mc2_updater.exe" : "apply_update.sh"; }

fs::path helperSource(Platform platform, const fs::path& game, const fs::path& programDir) {
    return (platform == Platform::Windows ? game : programDir) / helperName(platform);
}

bool helperCanRun(Platform platform, bool helperShipped, const fs::path& app) {
    return helperShipped && (platform != Platform::Mac || !app.empty());
}

std::vector<std::string> helperCommand(const HelperArgs& a) {
    const std::string version = versionText(a.version);
    const auto file = [&](const std::string& name) { return pathUtf8(a.work / name); };
    const auto names = wantedFiles(a.platform, a.version);
    if (a.platform == Platform::Windows)
        return {pathUtf8(a.helper), "--game", pathUtf8(a.game), "--zip", file(names[0]), "--version", version, "--wait-pid", std::to_string(a.pid), "--restart"};
    std::vector<std::string> out{"/bin/sh", pathUtf8(a.helper), "--game", pathUtf8(a.game), "--package", file(names[1]), "--update", file(names[0]),
                                 "--version", version, "--wait-pid", std::to_string(a.pid)};
    if (a.platform == Platform::Mac && !a.app.empty()) { out.push_back("--app"); out.push_back(pathUtf8(a.app)); }
    return out;
}

// ---- network ----

struct Updater::Net {
    struct Sink {
        CURL* curl = nullptr;
        std::string* text = nullptr;        // the answer in memory, or
        std::FILE* file = nullptr;          // the partial file
        fs::path path;
        std::uint64_t from = 0, want = 0, got = 0, limit = 0;
        bool decided = false, keep = false, tooLong = false, ioError = false, wrongRange = false;
        long long rangeStart = -1;   // from "Content-Range: bytes N-M/T" of the last answer
        std::atomic<std::uint64_t>* progress = nullptr;
    };
    static std::size_t header(char* p, std::size_t size, std::size_t n, void* user) {
        auto* s = static_cast<Sink*>(user);
        const std::string_view line(p, size * n);
        if (line.substr(0, 5) == "HTTP/") s->rangeStart = -1;   // a new status line: the answer of the next hop
        if (const auto start = contentRangeStart(line)) s->rangeStart = *start;
        return size * n;
    }
    static std::size_t write(char* p, std::size_t size, std::size_t n, void* user) {
        auto* s = static_cast<Sink*>(user);
        const std::size_t bytes = size * n;
        if (!s->decided) {   // the first body bytes: the status line is known, so is what to do with them
            s->decided = true;
            long status = 0;
            curl_easy_getinfo(s->curl, CURLINFO_RESPONSE_CODE, &status);
            s->keep = status == 200 || status == 206;
            if (status == 206 && s->rangeStart != static_cast<long long>(s->from)) { s->wrongRange = true; return 0; }   // not the bytes asked for
            if (s->file && s->keep && resumeAnswer(static_cast<int>(status), s->from, s->want) == Answer::Restart && s->from > 0) {
                std::fclose(s->file);   // the server sends the whole file: start the partial again
                s->file = openFile(s->path, false);
                s->from = 0;
                s->limit = s->want;
                if (!s->file) { s->ioError = true; return 0; }
            }
        }
        if (!s->keep) return bytes;   // a redirect's or an error's body: read and dropped
        if (s->got + bytes > s->limit) { s->tooLong = true; return 0; }
        if (s->text) s->text->append(p, bytes);
        else if (std::fwrite(p, 1, bytes, s->file) != bytes) { s->ioError = true; return 0; }
        s->got += bytes;
        if (s->progress) *s->progress = s->from + s->got;
        return bytes;
    }
    struct Result { CURLcode rc = CURLE_FAILED_INIT; int status = 0; std::string location; };
    // One transfer on a multi handle polled every 50 ms, so a quit or CANCEL is seen at once (as LobbyClient::Http::pump).
    static Result fetch(const std::string& url, Sink& sink, bool devLocal, bool longTransfer, const std::atomic<bool>& stop, const std::atomic<bool>& cancel,
                        const std::string& agent) {
        static std::once_flag once;
        std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
        Result r;
        CURL* c = curl_easy_init();
        if (!c) return r;
        sink.curl = c;
        const bool https = url.rfind("https://", 0) == 0;
        curl_slist* headers = curl_slist_append(nullptr, "Accept: application/vnd.github+json, application/octet-stream");
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(c, CURLOPT_USERAGENT, agent.c_str());   // the program name and version, nothing else
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);         // each redirect is checked by allowedUrl()
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef _WIN32
        curl_easy_setopt(c, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, https || !devLocal ? "https" : "http");
#else
        curl_easy_setopt(c, CURLOPT_PROTOCOLS, https || !devLocal ? CURLPROTO_HTTPS : CURLPROTO_HTTP);
#endif
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, longTransfer ? 15000L : 5000L);
        if (longTransfer) {   // no limit on the whole: a slow line still finishes; a stalled one ends after 30 s
            curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
            curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
        } else curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 10000L);
        // CURLOPT_RANGE, not RESUME_FROM: libcurl fails a 3xx answer to a resume before the redirect is read, and refuses a 200 (whole file).
        const std::string range = std::to_string(sink.from) + "-";
        if (sink.from > 0) curl_easy_setopt(c, CURLOPT_RANGE, range.c_str());
        curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, &Net::header);
        curl_easy_setopt(c, CURLOPT_HEADERDATA, &sink);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, &Net::write);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
        if (CURLM* multi = curl_multi_init()) {
#if LIBCURL_VERSION_NUM >= 0x081000
            curl_multi_setopt(multi, CURLMOPT_QUICK_EXIT, 1L);
#endif
            curl_multi_add_handle(multi, c);
            int running = 1;
            while (running > 0 && !stop.load() && !cancel.load()) {
                if (curl_multi_perform(multi, &running) != CURLM_OK) break;
                if (running > 0 && curl_multi_poll(multi, nullptr, 0, 50, nullptr) != CURLM_OK) break;
            }
            r.rc = CURLE_ABORTED_BY_CALLBACK;
            int left = 0;
            while (CURLMsg* msg = curl_multi_info_read(multi, &left)) if (msg->msg == CURLMSG_DONE) r.rc = msg->data.result;
            curl_multi_remove_handle(multi, c);
            curl_multi_cleanup(multi);
        }
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = static_cast<int>(status);
        char* location = nullptr;
        if (curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &location) == CURLE_OK && location) r.location = location;
        curl_slist_free_all(headers);
        curl_easy_cleanup(c);
        return r;
    }
};

Updater::Updater(std::string address, Version current, Platform platform, bool devLocal)
    : address_(std::move(address)), current_(current), platform_(platform), devLocal_(devLocal) {}

Updater::~Updater() {
    stop_ = true;
    cancel_ = true;
    if (thread_.joinable()) thread_.join();   // the pump sees stop_ within 50 ms
}

Updater::Status Updater::status() const {
    std::lock_guard lk(m_);
    Status s = status_;
    s.checkedBytes = checked_.load();
    return s;
}

Updater::Phase Updater::phase() const {
    std::lock_guard lk(m_);
    return status_.phase;
}

void Updater::check() {
    std::lock_guard lk(m_);
    if (status_.phase != Phase::Idle) return;
    status_.phase = Phase::Checking;
    thread_ = std::thread([this] { run(0, {}); });
}

void Updater::download(const fs::path& game) {
    std::lock_guard lk(m_);
    if (status_.phase != Phase::Available && status_.phase != Phase::Failed) return;
    if (!status_.release) return;
    if (thread_.joinable()) thread_.join();   // the check (or the failed download) has ended
    cancel_ = false;
    status_.phase = Phase::Downloading;
    status_.error.clear();
    status_.folderRefused = false;
    status_.doneBytes = 0;
    status_.checking = false;
    checked_ = 0;
    status_.totalBytes = status_.release->totalBytes();
    thread_ = std::thread([this, game] { run(1, game); });
}

void Updater::cancel() {
    std::lock_guard lk(m_);
    cancel_ = true;
    if (status_.phase == Phase::Ready) {
        status_.phase = Phase::Failed;
        status_.error = "Download stopped. UPDATE goes on where it stopped.";
    }
}

void Updater::fail(std::string text, bool folderRefused) {
    std::lock_guard lk(m_);
    status_.phase = Phase::Failed;
    status_.error = std::move(text);
    status_.folderRefused = folderRefused;
}

void Updater::run(int job, fs::path game) {
    const std::string agent = "mc2-vulkan-remastered/" + versionText(current_);
    // GET with redirects that allowedUrl() accepts (at most 5).
    const auto get = [&](std::string url, Net::Sink& sink, bool longTransfer) {
        Net::Result r;
        for (int hop = 0; hop < 6; ++hop) {
            if (!allowedUrl(url, devLocal_)) return Net::Result{};
            sink.decided = false;
            r = Net::fetch(url, sink, devLocal_, longTransfer, stop_, cancel_, agent);
            if (r.status < 300 || r.status >= 400 || r.location.empty()) return r;
            url = r.location;
        }
        return Net::Result{};
    };
    if (job == 0) {
        std::string body;
        Net::Sink sink;
        sink.text = &body;
        sink.limit = maxReleaseBytes;
        const auto r = get(address_, sink, false);
        std::optional<Release> release;
        if (r.rc == CURLE_OK && r.status == 200 && !sink.tooLong) release = parseRelease(body, current_, platform_, devLocal_);
        std::lock_guard lk(m_);
        status_.phase = release ? Phase::Available : Phase::None;   // no internet, an error, a slow answer: nothing visible
        status_.release = std::move(release);
        return;
    }
    Release release;
    {
        std::lock_guard lk(m_);
        release = *status_.release;
    }
    const fs::path work = workFolder(game, release.version);
    std::error_code ec;
    fs::create_directories(work, ec);
    if (ec || !fs::is_directory(work, ec)) return fail("The game folder cannot be written. Get the update from the release page.", true);
    // What an earlier try already holds (complete files, partial files) is on the disk and needs no new room; the extraction and backup stay.
    std::uint64_t held = 0;
    for (const auto& asset : release.files) {
        std::error_code e;
        const auto done = fs::file_size(work / asset.name, e);
        if (!e && done == asset.size) { held += asset.size; continue; }
        const auto partial = fs::file_size(work / (asset.name + ".part"), e);
        if (!e) held += (std::min<std::uint64_t>)(partial, asset.size);
    }
    const std::uint64_t needed = neededSpace(release.totalBytes(), held);
    const auto space = fs::space(work, ec);
    if (!ec && space.available < needed)
        return fail("Not enough free disk space. The update needs " + std::to_string((needed + (1ull << 20) - 1) >> 20) + " MiB.");
    std::uint64_t finished = 0;
    bool listFetchedNow = false;   // SHA256SUMS.txt came over the network in this attempt (not a kept copy from an earlier one)
    for (const auto& asset : release.files) {
        const fs::path final = work / asset.name;   // asset.name is one of our own names (parseRelease)
        const fs::path part = work / (asset.name + ".part");
        // A failed size or existence query is not an absent file: nothing is removed or truncated on a guess.
        const auto finalSize = fs::file_size(final, ec);
        if (!ec && finalSize == asset.size) { finished += asset.size; continue; }
        if (!queryFoundNothing(ec)) return fail("A downloaded file cannot be read. Close any program that holds it and try again.");
        fs::remove(final, ec);
        const bool partThere = fs::exists(part, ec);
        if (ec) return fail("A downloaded file cannot be read. Close any program that holds it and try again.");
        const std::uint64_t have = partThere ? fs::file_size(part, ec) : 0;
        if (ec) return fail("A downloaded file cannot be read. Close any program that holds it and try again.");
        const Resume resume = resumeFrom(have, asset.size);
        if (!resume.complete) {
            std::atomic<std::uint64_t> progress{resume.from};
            Net::Sink sink;
            sink.path = part;
            sink.from = resume.from;
            sink.want = asset.size;
            sink.limit = asset.size - resume.from;
            sink.progress = &progress;
            sink.file = openFile(part, !(resume.restart || resume.from == 0));
            if (!sink.file) return fail("The game folder cannot be written. Get the update from the release page.", true);
            std::atomic<bool> done{false};
            std::thread meter([&] {   // progress in MB for the window, while the transfer runs
                while (!done.load()) {
                    { std::lock_guard lk(m_); status_.doneBytes = finished + progress.load(); }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            });
            const auto r = get(asset.url, sink, true);
            done = true;
            meter.join();
            if (sink.file && std::fclose(sink.file) != 0) sink.ioError = true;   // the last buffered write can fail here
            if (stop_ || cancel_) return fail("Download stopped. UPDATE goes on where it stopped.");
            if (sink.ioError) return fail("The game folder cannot be written. Get the update from the release page.", true);
            if (sink.tooLong) { fs::remove(part, ec); return fail("A download was larger than the release says. Try again later."); }
            if (sink.wrongRange) { fs::remove(part, ec); return fail("The server sent the wrong part of a file. UPDATE starts it again."); }
            const Answer answer = resumeAnswer(r.status, sink.from, asset.size);
            if (answer == Answer::Refuse || (r.rc != CURLE_OK && answer != Answer::Complete))
                return fail("The download did not finish. UPDATE goes on where it stopped.");
        }
        const auto partSize = fs::file_size(part, ec);
        if (ec) return fail("The downloaded file cannot be read. UPDATE goes on where it stopped.");   // a local I/O error: the file is kept
        if (partSize != asset.size) { fs::remove(part, ec); return fail("A download has the wrong size. Try again."); }
        fs::rename(part, final, ec);
        if (ec) return fail("The game folder cannot be written. Get the update from the release page.", true);
        if (asset.name == sumsName) listFetchedNow = true;
        finished += asset.size;
        std::lock_guard lk(m_);
        status_.doneBytes = finished;
    }
    // Every file is checked against SHA256SUMS.txt before anything starts; on a mismatch the list goes (and the file, when the list is
    // fresh), so the next try fetches the list again before it judges the file (removeOnBadSum).
    const auto sumsText = readWholeFile(work / sumsName);
    if (!sumsText) return fail("The checksum list cannot be read. Close any program that holds it and try again.");   // kept: not damaged
    const auto sums = parseSums(*sumsText);
    { std::lock_guard lk(m_); status_.checking = true; }   // the window says "checking", not a stuck 0 %
    if (!sums) { fs::remove(work / sumsName, ec); return fail("The checksum list is damaged. Try again."); }
    for (const auto& name : wantedFiles(platform_, release.version)) {
        const auto it = sums->find(name);
        const std::string got = fileSha256(work / name, &cancel_, &checked_);
        if (cancel_ || stop_) return fail("Download stopped. UPDATE goes on where it stopped.");
        if (got.empty()) return fail("A downloaded file cannot be read. Close any program that holds it and try again.");   // I/O, not a wrong sum: kept
        if (it == sums->end() || got != it->second) {
            bool kept = false;   // a damaged file that cannot be removed (a scanner holds it) would fail the same way on every try
            for (const auto& gone : removeOnBadSum(name, listFetchedNow)) {
                std::error_code removeEc;
                fs::remove(work / gone, removeEc);
                if (removeEc) kept = true;
            }
            if (kept) return fail("A downloaded file is damaged and cannot be removed. Close any program that holds it, or get the update from the release page.");
            return fail(listFetchedNow ? "A downloaded file is damaged. It is fetched again: try again."
                                       : "A downloaded file does not match the checksum list. The list is fetched again: try again.");
        }
    }
    std::unique_lock lk(m_);
    if (cancel_) {
        lk.unlock();
        return fail("Download stopped. UPDATE goes on where it stopped.");
    }
    status_.phase = Phase::Ready;
    status_.doneBytes = status_.totalBytes;
}

}   // namespace mc2::update
