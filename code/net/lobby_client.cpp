// Client of the list of open games. See lobby_client.h and plans/MP-LOBBY-PROTOCOL-1226.md.
#include "lobby_client.h"
#include "../../3rdparty/include/nlohmann/json.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif
#include <curl/curl.h>

namespace mc2::net {
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {
constexpr const char* codeAlphabet = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";   // no 0 O 1 I L

bool decodeUtf8(std::string_view s, std::size_t& i, char32_t& cp) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    int extra = 0;
    char32_t min = 0;
    if (b0 < 0x80) { cp = b0; ++i; return true; }
    if ((b0 & 0xE0) == 0xC0) { extra = 1; cp = b0 & 0x1F; min = 0x80; }
    else if ((b0 & 0xF0) == 0xE0) { extra = 2; cp = b0 & 0x0F; min = 0x800; }
    else if ((b0 & 0xF8) == 0xF0) { extra = 3; cp = b0 & 0x07; min = 0x10000; }
    else { ++i; return false; }
    if (i + extra >= s.size()) { ++i; return false; }
    for (int k = 1; k <= extra; ++k) {
        const auto b = static_cast<unsigned char>(s[i + k]);
        if ((b & 0xC0) != 0x80) { ++i; return false; }
        cp = (cp << 6) | (b & 0x3F);
    }
    i += extra + 1;
    return cp >= min && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
}

bool dropChar(char32_t c) {
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0xAD || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E)
        || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF || (c >= 0xFFF9 && c <= 0xFFFB) || (c >= 0xFFFE && c <= 0xFFFF)
        || (c >= 0xE0000 && c <= 0xE007F);
}

void appendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) { out += static_cast<char>(0xC0 | (c >> 6)); out += static_cast<char>(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { out += static_cast<char>(0xE0 | (c >> 12)); out += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
    else { out += static_cast<char>(0xF0 | (c >> 18)); out += static_cast<char>(0x80 | ((c >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); out += static_cast<char>(0x80 | (c & 0x3F)); }
}

bool isHex16(std::string_view s) {
    return s.size() == 16 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); });
}
bool safeToken(std::string_view s, std::size_t maxLen, bool extended) {
    if (s.empty() || s.size() > maxLen) return false;
    return std::all_of(s.begin(), s.end(), [&](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-' || (extended && (c == '.' || c == '~' || c == '+' || c == '/' || c == '='));
    });
}
// "a.b.c.d:port": four numbers 0..255 without a sign or spare digits, port 1..65535.
bool parseEndpoint(std::string_view s, int& a, int& b) {
    int v[5] = {};
    std::size_t i = 0;
    for (int k = 0; k < 5; ++k) {
        const std::size_t start = i;
        int x = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9' && i - start < 5) x = x * 10 + (s[i++] - '0');
        if (i == start || (s[start] == '0' && i - start > 1)) return false;
        v[k] = x;
        const char sep = k < 3 ? '.' : ':';
        if (k < 4) { if (i >= s.size() || s[i] != sep) return false; ++i; }
    }
    if (i != s.size()) return false;
    for (int k = 0; k < 4; ++k) if (v[k] > 255) return false;
    if (v[4] < 1 || v[4] > 65535) return false;
    a = v[0]; b = v[1];
    return true;
}
bool homeAddress(int a, int b) {
    return a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
}
bool privateAddress(std::string_view s) {
    int a, b;
    return parseEndpoint(s, a, b) && homeAddress(a, b);
}
bool validAddress(std::string_view s) {
    int a, b;
    return parseEndpoint(s, a, b) && !homeAddress(a, b) && !(a == 100 && b >= 64 && b < 128);
}

const char* errorText(const std::string& code) {
    static const std::pair<const char*, const char*> table[] = {
        {"bad_request", "The list service did not accept this. Try another player name or game name."}, {"not_found", "That game is no longer in the list."},
        {"full", "That game is already full."}, {"too_many", "Too many requests. Try again in a moment."},
        {"old_version", "The game versions do not match."}, {"closed", "The game has been closed."},
        {"bad_code", "That is not a valid game code."}, {"ipv4_only", "The list service needs an IPv4 connection."}, {"no_service", "The internet list is not available."},
        {"network", "The list service cannot be reached."}, {"timeout", "The list service did not answer in time."},
        {"too_long", "The list service sent a too long answer."}, {"bad_response", "The list service sent an answer that cannot be used."},
        {"server", "The list service has a problem."}};
    for (const auto& row : table) if (code == row.first) return row.second;
    return nullptr;
}

// Nesting deeper than 16 is never a valid answer: refused before the parser sees it.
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
bool parseObject(std::string_view body, json& out) {
    if (!nestingOk(body)) return false;
    out = json::parse(body.begin(), body.end(), nullptr, false);
    return !out.is_discarded() && out.is_object();
}
// A text of the answer: must be a string; cleaned and cut. Missing = empty.
bool textField(const json& o, const char* key, std::size_t maxChars, std::string& out, bool required = false) {
    const auto it = o.find(key);
    if (it == o.end()) return !required;
    if (!it->is_string()) return false;
    out = lobbyCleanText(it->get_ref<const std::string&>(), maxChars);
    return !required || !out.empty();
}
bool strictField(const json& o, const char* key, bool (*valid)(std::string_view), std::string& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_string()) return false;
    out = it->get<std::string>();
    return valid(out);
}
bool validId(std::string_view s) { return safeToken(s, 64, false); }
bool validToken(std::string_view s) { return safeToken(s, 256, true); }
bool validCode(std::string_view s) { return s.size() <= 7 && !lobbyNormalizeCode(s).empty(); }
bool localList(const json& o, std::vector<std::string>& out) {
    const auto it = o.find("local");
    if (it == o.end()) return true;
    if (!it->is_array() || it->size() > 4) return false;
    for (const auto& e : *it) {
        if (!e.is_string() || !privateAddress(e.get_ref<const std::string&>())) return false;
        out.push_back(e.get<std::string>());
    }
    return true;
}
// Two players behind one router meet at these: most routers do not send a packet for their own public address back inside.
json homeList(const std::vector<std::string>& local) {
    json out = json::array();
    for (const auto& address : local)
        if (out.size() < 4 && privateAddress(address)) out.push_back(address);
    return out;
}
// The service hands this address on instead of the one the web call came from; an older service ignores it.
void addUdp(json& o, const std::string& endpoint) {
    if (validAddress(endpoint)) o["udp"] = endpoint.substr(0, endpoint.find(':'));
}
bool guestName(const json& o, std::string& out) {
    const auto it = o.find("guest");
    if (it == o.end()) return false;
    if (it->is_number_unsigned()) { out = std::to_string(it->get<std::uint64_t>()); return true; }
    if (!it->is_string()) return false;
    out = it->get<std::string>();
    return validId(out);
}

bool isHex32(std::string_view s) {
    return s.size() == 32 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
// gameId and relayTicket together or not at all; anything else is read as "no relay" and the direct way goes on as before.
void relayFields(const json& o, std::string& id, std::string& ticket) {
    const auto a = o.find("gameId"), b = o.find("relayTicket");
    if (a == o.end() || b == o.end() || !a->is_string() || !b->is_string()) return;
    if (isHex16(a->get_ref<const std::string&>()) && isHex32(b->get_ref<const std::string&>())) { id = a->get<std::string>(); ticket = b->get<std::string>(); }
}
bool relaySecret(std::string_view s) {
    return !s.empty() && s.size() <= 512 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 0x21 && c <= 0x7e; });
}
bool parseRelay(std::string_view body, LobbyRelayResult& out) {
    json o;
    if (!parseObject(body, o)) return false;
    if (o.contains("username") || o.contains("credential")) {
        if (!strictField(o, "username", relaySecret, out.username) || !strictField(o, "credential", relaySecret, out.credential) || out.username.size() > 256) return false;
    }
    if (o.contains("offer") && !strictField(o, "offer", validAddress, out.offer)) return false;
    if (const auto p = o.find("published"); p != o.end()) {
        if (!p->is_boolean()) return false;
        out.published = p->get<bool>();
    }
    return true;
}

bool parseGames(std::string_view body, std::vector<LobbyGame>& out) {
    json doc;
    if (!parseObject(body, doc)) return false;
    const auto it = doc.find("games");
    if (it == doc.end() || !it->is_array() || it->size() > 100) return false;
    for (const auto& g : *it) {
        LobbyGame game;
        if (!g.is_object() || !strictField(g, "id", validId, game.id) || !strictField(g, "build", isHex16, game.build)) return false;
        if (g.contains("mods") && !strictField(g, "mods", isHex16, game.mods)) return false;
        if (!textField(g, "name", 24, game.name, true) || !textField(g, "mission", 64, game.mission) || !textField(g, "title", 48, game.title)) return false;
        if (const auto age = g.find("age"); age != g.end()) {
            if (!age->is_number_integer() || age->get<std::int64_t>() < 0 || age->get<std::int64_t>() > 31536000) return false;
            game.age = age->get<std::int64_t>();
        }
        if (const auto p = g.find("private"); p != g.end()) {
            if (!p->is_boolean()) return false;
            game.isPrivate = p->get<bool>();
        }
        out.push_back(std::move(game));
    }
    return true;
}
bool parseHosted(std::string_view body, LobbyHosted& out) {
    json doc;
    if (!parseObject(body, doc)) return false;
    if (!strictField(doc, "id", validId, out.id) || !strictField(doc, "code", validCode, out.code) || !strictField(doc, "token", validToken, out.token)) return false;
    out.code = lobbyNormalizeCode(out.code);
    if (const auto w = doc.find("wait"); w != doc.end()) {
        if (!w->is_number_integer() || w->get<std::int64_t>() < 1 || w->get<std::int64_t>() > 60) return false;
        out.wait = static_cast<int>(w->get<std::int64_t>());
    }
    return true;
}
bool parseGuests(std::string_view body, std::vector<LobbyGuest>& out) {
    json doc;
    if (!parseObject(body, doc)) return false;
    const auto it = doc.find("guests");
    if (it == doc.end() || !it->is_array() || it->size() > 8) return false;
    for (const auto& g : *it) {
        LobbyGuest guest;
        if (!g.is_object() || !guestName(g, guest.guest) || !strictField(g, "address", validAddress, guest.address) || !localList(g, guest.local)) return false;
        relayFields(g, guest.gameId, guest.relayTicket);
        out.push_back(std::move(guest));
    }
    return true;
}
bool parseJoined(std::string_view body, LobbyJoined& out) {
    json doc;
    if (!parseObject(body, doc)) return false;
    if (!strictField(doc, "address", validAddress, out.address) || !localList(doc, out.local)) return false;
    if (doc.contains("guest") && !guestName(doc, out.guest)) return false;
    relayFields(doc, out.gameId, out.relayTicket);
    return true;
}
std::string answerError(std::string_view body) {
    json doc;
    if (!parseObject(body, doc)) return {};
    const auto it = doc.find("error");
    if (it == doc.end() || !it->is_string() || !errorText(it->get_ref<const std::string&>())) return {};
    return it->get<std::string>();
}

std::string requestBody(const json& o) { return o.dump(-1, ' ', false, json::error_handler_t::replace); }

struct Url {
    bool https = true;
    std::string host, base;
    int port = 443;
};
// https://host[:port][/prefix]; http only to 127.0.0.1 (the test override). Anything else is no address.
bool parseUrl(std::string_view s, Url& u) {
    if (s.substr(0, 8) == "https://") { u.https = true; s.remove_prefix(8); u.port = 443; }
    else if (s.substr(0, 7) == "http://") { u.https = false; s.remove_prefix(7); u.port = 80; }
    else return false;
    const auto slash = s.find('/');
    std::string_view hostPort = s.substr(0, slash);
    u.base = slash == std::string_view::npos ? std::string() : std::string(s.substr(slash));
    while (!u.base.empty() && u.base.back() == '/') u.base.pop_back();
    if (!u.base.empty() && !std::all_of(u.base.begin(), u.base.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '/' || c == '.' || c == '_' || c == '-'; })) return false;
    const auto colon = hostPort.find(':');
    u.host = std::string(hostPort.substr(0, colon));
    if (colon != std::string_view::npos) {
        const auto p = hostPort.substr(colon + 1);
        if (p.empty() || p.size() > 5 || !std::all_of(p.begin(), p.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
        u.port = std::atoi(std::string(p).c_str());
        if (u.port < 1 || u.port > 65535) return false;
    }
    if (u.host.empty() || !std::all_of(u.host.begin(), u.host.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-'; })) return false;
    return u.https || u.host == "127.0.0.1";
}

#ifdef _WIN32
// The user's manual proxy from the Windows internet settings (brief point 3); none when automatic detection or a script is set (not followed),
// its bypass list goes to NOPROXY. WinHTTP's own default is the machine setting, which libcurl cannot read the same way.
// libcurl itself only reads the environment. The text is never logged.
std::string systemProxy(bool https, std::string& bypass) {
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG cfg{};
    std::string out;
    if (!WinHttpGetIEProxyConfigForCurrentUser(&cfg)) return out;
    if (cfg.lpszProxy && !cfg.fAutoDetect && !cfg.lpszAutoConfigUrl) {
        std::wstring all = cfg.lpszProxy;
        std::string pick;
        std::size_t pos = 0;
        while (pos <= all.size()) {   // "host:port" or "http=host:port;https=host:port"
            std::size_t end = all.find_first_of(L"; ", pos);
            if (end == std::wstring::npos) end = all.size();
            std::wstring part = all.substr(pos, end - pos);
            pos = end + 1;
            if (part.empty()) continue;
            const std::wstring want = https ? L"https=" : L"http=";
            if (part.compare(0, want.size(), want) == 0) { part.erase(0, want.size()); pick.assign(part.begin(), part.end()); break; }
            if (part.find(L'=') == std::wstring::npos && pick.empty()) pick.assign(part.begin(), part.end());
        }
        if (!pick.empty() && std::all_of(pick.begin(), pick.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == ':' || c == '/'; })) out = pick;
        if (!out.empty() && cfg.lpszProxyBypass) {   // "a;b;<local>" -> "a,b"
            for (wchar_t ch : std::wstring(cfg.lpszProxyBypass)) {
                if (ch == L';' || ch == L' ') ch = L',';
                if (ch < 0x80) bypass += static_cast<char>(ch);
            }
            for (std::size_t at; (at = bypass.find("<local>")) != std::string::npos;) bypass.erase(at, 7);
        }
    }
    if (cfg.lpszProxy) GlobalFree(cfg.lpszProxy);
    if (cfg.lpszProxyBypass) GlobalFree(cfg.lpszProxyBypass);
    if (cfg.lpszAutoConfigUrl) GlobalFree(cfg.lpszAutoConfigUrl);
    return out;
}
#endif

// The step of a failed request, for the log: never an address.
const char* failedStep(CURLcode rc, curl_off_t connectTime) {
    switch (rc) {
    case CURLE_COULDNT_RESOLVE_HOST: case CURLE_COULDNT_RESOLVE_PROXY: return "name lookup";
    case CURLE_COULDNT_CONNECT: return "connect";
    case CURLE_OPERATION_TIMEDOUT: return connectTime == 0 ? "connect" : "answer";   // nothing connected yet: the lookup or the connect stalled
    case CURLE_SSL_CONNECT_ERROR: case CURLE_PEER_FAILED_VERIFICATION: case CURLE_SSL_CERTPROBLEM: case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_CIPHER: case CURLE_SSL_ISSUER_ERROR: case CURLE_SSL_CRL_BADFILE: case CURLE_SSL_INVALIDCERTSTATUS: return "TLS";
    default: return "answer";
    }
}

struct Response {
    int status = 0;
    std::string body;
    std::string error;   // "", network, timeout, too_long, aborted
};
}   // namespace

bool lobbyErrorKnown(std::string_view code) { return errorText(std::string(code)) != nullptr; }

std::string lobbyCleanText(std::string_view text, std::size_t maxChars) {
    std::string out;
    std::size_t chars = 0;
    for (std::size_t i = 0; i < text.size() && chars < maxChars;) {
        char32_t c = 0;
        if (!decodeUtf8(text, i, c) || dropChar(c)) continue;
        appendUtf8(out, c);
        ++chars;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    out.erase(0, out.find_first_not_of(' ') == std::string::npos ? out.size() : out.find_first_not_of(' '));
    return out;
}

bool lobbyProbesIpv6(long curlCode, long httpStatus, long long connectTimeUs, bool viaProxy, bool ipv4Reached) {
    // Never once this client has had an answer over IPv4 (then the line has IPv4 and the failure is a hiccup). Only a direct request that failed in the lookup, the connect or a stalled connect (6, 7, 28 with nothing connected), before any answer.
    return !viaProxy && !ipv4Reached && httpStatus == 0 && connectTimeUs == 0 && (curlCode == CURLE_COULDNT_RESOLVE_HOST || curlCode == CURLE_COULDNT_CONNECT || curlCode == CURLE_OPERATION_TIMEDOUT);
}

std::string lobbyFailureCode(long curlCode, bool answersOverIpv6) {
    if (answersOverIpv6) return "ipv4_only";   // the IPv4 attempt failed before any answer but the host connects over IPv6: a line with only IPv6
    return curlCode == CURLE_OPERATION_TIMEDOUT ? "timeout" : "network";
}

std::string lobbyNormalizeCode(std::string_view text) {
    std::string code;
    for (char c : text) {
        if (c == ' ' || c == '-' || c == '\t') continue;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (c == '\0' || !std::strchr(codeAlphabet, c)) return {};
        code += c;
    }
    if (code.size() != 6) return {};
    return code.substr(0, 3) + "-" + code.substr(3);
}

// One request at a time, abortable from any thread. abort() makes the request of the current token (and any earlier) fail with "aborted".
struct LobbyClient::Http {
    std::atomic<std::uint64_t> token{0};
    std::mutex hm;
    std::atomic<bool> ipv4Reached{false};
    void abort() { ++token; }
    struct Ctx { std::string* body; bool tooLong = false; std::atomic<std::uint64_t>* token; std::uint64_t mine; };
    static std::size_t write(char* p, std::size_t sz, std::size_t n, void* user) {
        auto* c = static_cast<Ctx*>(user);
        if (c->body->size() + sz * n > lobbyMaxAnswerBytes) { c->tooLong = true; return 0; }
        c->body->append(p, sz * n);
        return sz * n;
    }
    // One transfer on a multi handle polled every 50 ms: a cancel is seen at once, not at libcurl's next progress call (up to a second away).
    CURLcode pump(CURL* c, std::uint64_t mine) {
        CURLM* multi = curl_multi_init();
        CURLcode rc = CURLE_FAILED_INIT;
        if (!multi) return rc;
#if LIBCURL_VERSION_NUM >= 0x081000
        curl_multi_setopt(multi, CURLMOPT_QUICK_EXIT, 1L);   // do not wait for a name lookup that is still running when we give up
#endif
        curl_multi_add_handle(multi, c);
        int running = 1;
        while (running > 0 && token.load() == mine) {
            if (curl_multi_perform(multi, &running) != CURLM_OK) break;
            if (running > 0 && curl_multi_poll(multi, nullptr, 0, 50, nullptr) != CURLM_OK) break;
        }
        rc = CURLE_ABORTED_BY_CALLBACK;
        int left = 0;
        while (CURLMsg* msg = curl_multi_info_read(multi, &left)) if (msg->msg == CURLMSG_DONE) rc = msg->data.result;
        curl_multi_remove_handle(multi, c);
        curl_multi_cleanup(multi);
        return rc;
    }
    // After a failed IPv4 attempt: does the host accept a plain TCP connection over IPv6? Then the line has only IPv6 (no TLS, so no revocation
    // check). Same polled loop, short limit, quick exit; never run for a cancelled request.
    bool reachableOverIpv6(const Url& u, std::uint64_t mine) {
        CURL* v6 = curl_easy_init();
        if (!v6) return false;
        curl_easy_setopt(v6, CURLOPT_URL, ("http://" + u.host + ":" + std::to_string(u.port) + "/").c_str());
        curl_easy_setopt(v6, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V6);
        curl_easy_setopt(v6, CURLOPT_CONNECT_ONLY, 1L);
        curl_easy_setopt(v6, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(v6, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
        const bool ok = pump(v6, mine) == CURLE_OK;
        curl_easy_cleanup(v6);
        return ok;
    }
    Response perform(const Url& u, bool post, const std::string& path, const std::string& body, int timeoutSec, std::uint64_t mine) {
        static std::once_flag once;
        std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
        Response r;
        CURL* c = curl_easy_init();
        if (!c) { r.error = "network"; return r; }
        Ctx ctx{&r.body, false, &token, mine};
        const std::string url = std::string(u.https ? "https://" : "http://") + u.host + ":" + std::to_string(u.port) + u.base + path;
        curl_slist* headers = post ? curl_slist_append(nullptr, "Content-Type: application/json") : nullptr;
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        if (post) { curl_easy_setopt(c, CURLOPT_POST, 1L); curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.c_str()); curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size())); curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers); }
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(c, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef _WIN32
        // WinHTTP never checked revocation; Schannel's strict check fails behind virus scanners and filters that block the CRL. Still checked when reachable.
        curl_easy_setopt(c, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, u.https ? "https" : "http");
#else
        curl_easy_setopt(c, CURLOPT_PROTOCOLS, u.https ? CURLPROTO_HTTPS : CURLPROTO_HTTP);
#endif
        std::string proxy, bypass;
        const bool envProxy = std::getenv("https_proxy") || std::getenv("HTTPS_PROXY") || std::getenv("http_proxy") || std::getenv("HTTP_PROXY") || std::getenv("all_proxy") || std::getenv("ALL_PROXY");
#ifdef _WIN32
        if (!envProxy) proxy = systemProxy(u.https, bypass);
#endif
        if (!proxy.empty()) {
            curl_easy_setopt(c, CURLOPT_PROXY, proxy.c_str());
            if (!bypass.empty()) curl_easy_setopt(c, CURLOPT_NOPROXY, bypass.c_str());
        }
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, static_cast<long>(timeoutSec) * 1000);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeoutSec) * 1000);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, &Http::write);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
        CURLcode rc = pump(c, mine);
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = static_cast<int>(status);
        if (status != 0) ipv4Reached = true;   // an answer came over IPv4: from now on a failure is no sign of an IPv6-only line
        if (rc != CURLE_OK) {
            curl_off_t connected = 0;
            curl_easy_getinfo(c, CURLINFO_CONNECT_TIME_T, &connected);
            long usedProxy = 0;
#if LIBCURL_VERSION_NUM >= 0x080700
            curl_easy_getinfo(c, CURLINFO_USED_PROXY, &usedProxy);
#endif
            const bool viaProxy = usedProxy != 0 || !proxy.empty() || envProxy;
            r.error = ctx.tooLong ? "too_long" : token.load() != mine ? "aborted" : lobbyFailureCode(rc, lobbyProbesIpv6(rc, r.status, connected, viaProxy, ipv4Reached.load()) && reachableOverIpv6(u, mine));
            if (r.error != "aborted" && token.load() != mine) r.error = "aborted";
            if (r.error != "aborted") std::fprintf(stderr, "lobby: list not reached at %s, curl error %d\n", failedStep(rc, connected), static_cast<int>(rc));
        }
        curl_slist_free_all(headers);
        curl_easy_cleanup(c);
        return r;
    }
};

LobbyClient::LobbyClient(std::string address) : address_(std::move(address)), http_(std::make_unique<Http>()) {}

LobbyClient::~LobbyClient() {
    {
        std::lock_guard lk(m_);
        stop_ = true;
    }
    http_->abort();
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void LobbyClient::setLimits(int requestSec, int waitSec) {
    std::lock_guard lk(m_);
    requestSec_ = std::max(1, requestSec);
    waitSec_ = std::max(1, waitSec);
}

bool LobbyClient::busy() const {
    std::lock_guard lk(m_);
    return inFlight_ || !jobs_.empty() || hosting_;
}

std::vector<LobbyEvent> LobbyClient::poll() {
    std::lock_guard lk(m_);
    std::vector<LobbyEvent> out;
    out.swap(events_);
    return out;
}

void LobbyClient::ensureThread() {   // m_ held
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
}

void LobbyClient::push(Job job) {
    std::lock_guard lk(m_);
    if (job.kind == Job::Kind::List && listPending_) return;
    if (job.kind == Job::Kind::Host) {
        if (hosting_) queueClose(hosted_);
        cancelLocked();
        hostRequest_ = job.host;
        seen_.clear();
    }
    job.gen = gen_;
    LobbyEvent e;
    if (job.kind == Job::Kind::List) e.kind = LobbyEvent::Kind::ListError;
    Url url;
    if (!parseUrl(address_, url)) {
        e.errorCode = "no_service";
        e.errorText = errorText("no_service");
        events_.push_back(e);
        return;
    }
    if (job.kind == Job::Kind::List) listPending_ = true;
    jobs_.push_back(std::move(job));
    if (inFlight_ && active_ == Job::Kind::Wait) http_->abort();   // a waiting request in flight gives way (nothing else is aborted); the loop goes on after this job
    ensureThread();
    cv_.notify_all();
}

void LobbyClient::list(std::uint32_t proto) {
    Job j;
    j.kind = Job::Kind::List;
    j.proto = proto;
    push(std::move(j));
}

void LobbyClient::host(const LobbyHostRequest& request) {
    LobbyEvent e;
    if (!isHex16(request.build) || (!request.mods.empty() && !isHex16(request.mods)) || request.port < 1 || request.port > 65535) {
        e.errorCode = "bad_request";
        e.errorText = errorText("bad_request");
        std::lock_guard lk(m_);
        events_.push_back(e);
        return;
    }
    Job j;
    j.kind = Job::Kind::Host;
    j.host = request;
    push(std::move(j));
}

void LobbyClient::join(const LobbyJoinRequest& request) {
    Job j;
    j.kind = Job::Kind::Join;
    j.join = request;
    if (!j.join.code.empty()) {
        j.join.code = lobbyNormalizeCode(request.code);
        if (j.join.code.empty()) {
            LobbyEvent e;
            e.errorCode = "bad_code";
            e.errorText = errorText("bad_code");
            std::lock_guard lk(m_);
            events_.push_back(e);
            return;
        }
        j.join.id.clear();
    }
    if ((j.join.code.empty() && !validId(j.join.id)) || !isHex16(j.join.build) || j.join.port < 1 || j.join.port > 65535) {
        LobbyEvent e;
        e.errorCode = "bad_request";
        e.errorText = errorText("bad_request");
        std::lock_guard lk(m_);
        events_.push_back(e);
        return;
    }
    push(std::move(j));
}

void LobbyClient::relay(const LobbyRelayRequest& request) {
    if (!isHex16(request.gameId) || !isHex16(request.guest) || !isHex32(request.ticket) || (!request.offer.empty() && !validAddress(request.offer))) {
        LobbyEvent e;   // a call the client refuses is a refusal: the caller stops asking
        e.kind = LobbyEvent::Kind::Relay;
        e.relay.guest = request.guest;
        e.relay.unavailable = true;
        std::lock_guard lk(m_);
        events_.push_back(std::move(e));
        return;
    }
    Job j;
    j.kind = Job::Kind::Relay;
    j.relay = request;
    push(std::move(j));
}

void LobbyClient::queueClose(const LobbyHosted& host) {
    Job j;
    j.kind = Job::Kind::Close;
    j.id = host.id;
    j.token = host.token;
    jobs_.push_front(std::move(j));
}

void LobbyClient::closeHosted() {
    std::lock_guard lk(m_);
    if (hosting_) queueClose(hosted_);
    cancelLocked();
}

void LobbyClient::cancel() {
    std::lock_guard lk(m_);
    cancelLocked();
}

void LobbyClient::cancelLocked() {
    ++gen_;
    backoff_ = 0;   // a cancelled match's error backoff must not delay the next match
    nextAllowed_ = Clock::now();
    reregAllowed_ = nextAllowed_;
    std::erase_if(jobs_, [](const Job& j) { return j.kind != Job::Kind::Close; });
    events_.clear();
    hosting_ = listPending_ = false;
    reregs_ = 0;
    if (inFlight_ && active_ != Job::Kind::Host && active_ != Job::Kind::Close) http_->abort();
    cv_.notify_all();
}

void LobbyClient::emit(const Job& job, LobbyEvent event, int backOff) {
    std::lock_guard lk(m_);
    if (job.gen != gen_) {
        if (event.kind == LobbyEvent::Kind::Hosted) queueClose(event.hosted);
        return;
    }
    if (job.kind == Job::Kind::List) {
        listPending_ = false;
        if (event.kind == LobbyEvent::Kind::Error) event.kind = LobbyEvent::Kind::ListError;
    }
    const auto now = Clock::now();
    const bool recovered = job.kind == Job::Kind::Wait && backOff < 0 && backoff_ != 0;
    if (backOff == 1) {
        const int next = backoff_ == 0 ? 2 : std::min(60, backoff_ * 2);
        backoff_ = next;
        nextAllowed_ = now + std::chrono::seconds(next);
    } else if (backOff < 0) {
        backoff_ = 0;
        nextAllowed_ = job.kind == Job::Kind::Wait ? now + std::chrono::seconds(1) : now;   // a waiting loop never spins
    }
    if (job.kind == Job::Kind::Wait && backOff < 0) reregs_ = 0;   // a wait that worked: the game is known
    if (event.kind == LobbyEvent::Kind::Guests) {   // a guest already delivered is ignored; an answer with none new is only a renewal
        std::vector<LobbyGuest> fresh;
        for (auto& g : event.guests) {
            if (std::find(seen_.begin(), seen_.end(), g.guest) != seen_.end()) continue;
            seen_.push_back(g.guest);
            fresh.push_back(std::move(g));
        }
        if (seen_.size() > 8) seen_.erase(seen_.begin(), seen_.end() - 8);
        if (fresh.empty() && !recovered) return;
        event.guests = std::move(fresh);
    }
    if (event.kind == LobbyEvent::Kind::Hosted) {
        hosting_ = true;
        hosted_ = event.hosted;
    } else if (job.kind == Job::Kind::Host && event.kind == LobbyEvent::Kind::Error) {
        LobbyEvent closed;
        closed.kind = LobbyEvent::Kind::Closed;
        events_.push_back(std::move(event));
        events_.push_back(std::move(closed));
        return;
    }
    if (event.kind == LobbyEvent::Kind::Closed && job.kind == Job::Kind::Wait) hosting_ = false;
    events_.push_back(std::move(event));
}

void LobbyClient::reRegister(const Job& job) {
    {
        std::lock_guard lk(m_);
        if (job.gen != gen_ || !hosting_) return;
        hosting_ = false;
        LobbyEvent event;
        event.kind = LobbyEvent::Kind::Reopening;
        events_.push_back(std::move(event));
        seen_.clear();
        reregAllowed_ = Clock::now() + std::chrono::seconds(std::min(60, 2 << std::min(reregs_++, 5)));   // a game forgotten again and again is not registered in a loop
        Job h;
        h.kind = Job::Kind::Host;
        h.gen = gen_;
        h.host = hostRequest_;
        jobs_.push_front(std::move(h));
    }
    cv_.notify_all();
}

void LobbyClient::run() {
    std::unique_lock lk(m_);
    for (;;) {
        cv_.wait(lk, [&] { return stop_ || !jobs_.empty() || hosting_; });
        if (stop_) return;
        const auto now = Clock::now();
        // A Close always goes; the network backoff holds the rest; a re-register Host job also waits for its own delay.
        const auto held = [&](const Job& j) {
            return j.kind != Job::Kind::Close && (now < nextAllowed_ || (j.kind == Job::Kind::Host && now < reregAllowed_));
        };
        const auto ready = std::find_if_not(jobs_.begin(), jobs_.end(), held);
        if (jobs_.empty() ? now < nextAllowed_ : ready == jobs_.end()) {
            cv_.wait_until(lk, now < nextAllowed_ ? nextAllowed_ : reregAllowed_);
            continue;
        }
        Job job;
        if (!jobs_.empty()) {
            job = std::move(*ready);
            jobs_.erase(ready);
        } else {
            job.kind = Job::Kind::Wait;
            job.gen = gen_;
            job.id = hosted_.id;
            job.token = hosted_.token;
            job.seen = seen_;
        }
        const std::uint64_t token = http_->token.load();
        inFlight_ = true;
        active_ = job.kind;
        lk.unlock();
        execute(job, token);
        lk.lock();
        inFlight_ = false;
    }
}

void LobbyClient::execute(const Job& job, std::uint64_t token) {
    int requestSec, waitSec;
    {
        std::lock_guard lk(m_);
        if (job.kind != Job::Kind::Close && job.gen != gen_) return;
        requestSec = requestSec_;
        waitSec = std::max(waitSec_, hosted_.wait + 10);
    }
    Url url;
    if (!parseUrl(address_, url)) {
        LobbyEvent e;
        e.errorCode = "no_service";
        e.errorText = errorText("no_service");
        emit(job, e, 0);
        return;
    }
    if (job.kind == Job::Kind::Relay) {
        const auto& q = job.relay;
        LobbyEvent event;
        event.kind = LobbyEvent::Kind::Relay;
        event.relay.guest = q.guest;
        json rb = {{"id", q.gameId}, {"guest", q.guest}, {"ticket", q.ticket}};
        if (!q.offer.empty()) rb["offer"] = q.offer;
        const Response r = http_->perform(url, true, "/v1/relay", requestBody(rb), 5, token);
        if (r.error == "aborted") return;
        // 202 and a failed call: ask again (the meeting itself ends at its own deadline); a refusal of any kind: never again.
        if (!r.error.empty() || r.status == 202) event.relay.again = true;
        else if (r.status != 200 || !parseRelay(r.body, event.relay)) event.relay.unavailable = true;
        emit(job, std::move(event), 0);
        return;
    }
    auto textOf = [](const std::string& s, std::size_t n) { return lobbyCleanText(s, n); };
    std::string path, body;
    bool post = true;
    int timeout = requestSec;
    json o;
    switch (job.kind) {
    case Job::Kind::List:
        post = false;
        path = "/v1/games?proto=" + std::to_string(job.proto);
        break;
    case Job::Kind::Host: {
        const auto& h = job.host;
        // The service hands the home addresses on only when both players have the same public address.
        o = {{"v", 1}, {"proto", h.proto}, {"build", h.build}, {"name", textOf(h.name, 24)}, {"mission", textOf(h.mission, 64)}, {"title", textOf(h.title, 48)},
             {"mods", h.mods.empty() ? std::string(16, '0') : h.mods}, {"private", h.isPrivate}, {"port", h.port}, {"local", homeList(h.local)}};
        addUdp(o, h.udp);
        o["relay"] = 1;   // this game can use the relay; a service or partner without it ignores the field
        path = "/v1/games";
        break;
    }
    case Job::Kind::Join: {
        const auto& j = job.join;
        o = {{"v", 1}, {"proto", j.proto}, {"build", j.build}, {"port", j.port}, {"local", homeList(j.local)}};
        addUdp(o, j.udp);
        o["relay"] = 1;
        if (!j.code.empty()) o["code"] = j.code; else o["id"] = j.id;
        path = "/v1/join";
        break;
    }
    case Job::Kind::Wait:
        o = {{"token", job.token}, {"seen", job.seen}};
        path = "/v1/games/" + job.id + "/wait";
        timeout = waitSec;
        break;
    case Job::Kind::Close:
        o = {{"token", job.token}};
        path = "/v1/games/" + job.id + "/close";
        break;
    case Job::Kind::Relay:
        return;
    }
    if (post) body = requestBody(o);
    Response r = http_->perform(url, post, path, body, timeout, token);
    if (job.kind == Job::Kind::Close || r.error == "aborted") return;
    LobbyEvent e;
    auto fail = [&](const std::string& code, bool backOff) {
        e = LobbyEvent{};
        e.kind = LobbyEvent::Kind::Error;
        e.errorCode = code;
        e.errorText = errorText(code);
        if (job.kind == Job::Kind::Wait && !backOff) {   // the entry is gone: not_found = the service forgot it, register again
            if (code == "not_found") return reRegister(job);
            e.kind = LobbyEvent::Kind::Closed;
        }
        emit(job, e, backOff ? 1 : 0);
    };
    if (!r.error.empty()) return fail(r.error, true);
    if (r.status >= 300 && r.status < 400) return fail("bad_response", true);
    if (r.status == 429) return fail("too_many", true);
    if (r.status == 503 && answerError(r.body) == "closed") return fail("closed", false);
    if (r.status >= 500) return fail("server", true);
    if (r.status >= 400) {
        std::string code = answerError(r.body);
        if (code.empty()) code = r.status == 404 ? "not_found" : "bad_request";
        return fail(code, code == "too_many");
    }
    if (r.status < 200 || r.status > 299) return fail("bad_response", true);
    switch (job.kind) {
    case Job::Kind::List:
        e.kind = LobbyEvent::Kind::Games;
        if (!parseGames(r.body, e.games)) return fail("bad_response", true);
        break;
    case Job::Kind::Host:
        e.kind = LobbyEvent::Kind::Hosted;
        if (!parseHosted(r.body, e.hosted)) return fail("bad_response", true);
        break;
    case Job::Kind::Join:
        e.kind = LobbyEvent::Kind::Joined;
        if (!parseJoined(r.body, e.joined)) return fail("bad_response", true);
        break;
    case Job::Kind::Wait:
        e.kind = LobbyEvent::Kind::Guests;
        if (!parseGuests(r.body, e.guests)) return fail("bad_response", true);
        break;
    case Job::Kind::Close:
    case Job::Kind::Relay:
        break;
    }
    emit(job, std::move(e), -1);
}
}
