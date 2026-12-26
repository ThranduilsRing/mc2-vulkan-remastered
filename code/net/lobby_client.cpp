// Client of the list of open games. See lobby_client.h and plans/MP-LOBBY-PROTOCOL-1226.md.
#include "lobby_client.h"
#include "../../3rdparty/include/nlohmann/json.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#else
#include <curl/curl.h>
#include <mutex>
#endif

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
        {"bad_request", "The list service did not accept the request."}, {"not_found", "That game is no longer in the list."},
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
bool guestName(const json& o, std::string& out) {
    const auto it = o.find("guest");
    if (it == o.end()) return false;
    if (it->is_number_unsigned()) { out = std::to_string(it->get<std::uint64_t>()); return true; }
    if (!it->is_string()) return false;
    out = it->get<std::string>();
    return validId(out);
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
        out.push_back(std::move(guest));
    }
    return true;
}
bool parseJoined(std::string_view body, LobbyJoined& out) {
    json doc;
    if (!parseObject(body, doc)) return false;
    if (!strictField(doc, "address", validAddress, out.address) || !localList(doc, out.local)) return false;
    if (doc.contains("guest") && !guestName(doc, out.guest)) return false;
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

struct Response {
    int status = 0;
    std::string body;
    std::string error;   // "", network, timeout, too_long, aborted
};
}   // namespace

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
#ifdef _WIN32
    // Asynchronous WinHTTP: only the worker thread calls the API and none of its calls blocks; the callback only notes what happened.
    // An abort or the deadline closes the handles from that same thread, so a handle is never used and closed at the same time.
    struct Ctx {
        std::mutex m;
        std::condition_variable cv;
        DWORD event = 0;       // the operation that completed last (0 = none yet)
        DWORD_PTR info = 0;    // bytes, for data available and read complete
        DWORD error = 0;
        bool closed = false;
        std::string sendBody;    // what an outstanding send or read may still touch lives here, not on the caller's stack
        std::vector<char> buf = std::vector<char>(8192);
    };
    // The request's context is a heap reference to Ctx; the callback of HANDLE_CLOSING (the last one) releases it, so a late callback
    // never meets a destroyed object, however long after the abort it arrives.
    static void CALLBACK onStatus(HINTERNET, DWORD_PTR user, DWORD status, void* info, DWORD len) {
        auto* ref = reinterpret_cast<std::shared_ptr<Ctx>*>(user);
        if (!ref) return;
        const std::shared_ptr<Ctx> keep = *ref;
        Ctx* c = keep.get();
        if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
            {
                std::lock_guard lk(c->m);
                c->closed = true;
            }
            c->cv.notify_all();
            delete ref;
            return;
        }
        std::lock_guard lk(c->m);
        switch (status) {
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: c->error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError; c->event = status; break;
        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: c->info = *static_cast<DWORD*>(info); c->event = status; break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: c->info = len; c->event = status; break;
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: c->event = status; break;
        default: return;
        }
        c->cv.notify_all();
    }
    void abort() { ++token; }
    Response perform(const Url& u, bool post, const std::string& path, const std::string& body, int timeoutSec, std::uint64_t mine) {
        Response r;
        const auto deadline = Clock::now() + std::chrono::seconds(timeoutSec);
        auto widen = [](const std::string& s) { return std::wstring(s.begin(), s.end()); };   // validated ASCII
        // The service refuses callers that come over IPv6 and WinHTTP prefers IPv6 on a line with both: the A record is
        // resolved here and given to WinHTTP to connect to. Host name, TLS name and certificate checks stay the service's own.
        // The lookup runs on a helper thread that owns its result: a cancel or the deadline does not wait for a slow DNS.
        struct Lookup { std::atomic<bool> done{false}; std::string text; };
        const auto lookup = std::make_shared<Lookup>();
        std::thread([lookup, host = u.host] {
            WSADATA wsa;
            if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
                addrinfo hints{}, *found = nullptr;
                hints.ai_family = AF_INET;
                hints.ai_socktype = SOCK_STREAM;
                if (getaddrinfo(host.c_str(), nullptr, &hints, &found) == 0 && found) {
                    char text[INET_ADDRSTRLEN] = {};
                    if (inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr, text, sizeof text)) lookup->text = text;
                }
                if (found) freeaddrinfo(found);
                WSACleanup();
            }
            lookup->done = true;
        }).detach();
        while (!lookup->done && token.load() == mine && Clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (token.load() != mine) { r.error = "aborted"; return r; }
        const std::wstring ipv4 = lookup->done ? widen(lookup->text) : std::wstring();   // not answered in time: the system's own choice
        const auto owner = std::make_shared<Ctx>();
        Ctx& ctx = *owner;
        ctx.sendBody = body;
        HINTERNET ses = WinHttpOpen(L"MC2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        if (!ses) { r.error = "network"; return r; }
        WinHttpSetStatusCallback(ses, &Http::onStatus, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0);
        const int ms = timeoutSec * 1000;
        WinHttpSetTimeouts(ses, ms, ms, ms, ms);
        DWORD protocols = 0x0800 | 0x2000;   // TLS 1.2 and 1.3; refused by an old system: its default stays
        WinHttpSetOption(ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
        HINTERNET con = WinHttpConnect(ses, widen(u.host).c_str(), static_cast<INTERNET_PORT>(u.port), 0);
        HINTERNET req = con ? WinHttpOpenRequest(con, post ? L"POST" : L"GET", widen(u.base + path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, u.https ? WINHTTP_FLAG_SECURE : 0) : nullptr;
        auto finish = [&](const char* error) {
            if (req) {
                WinHttpCloseHandle(req);
                std::unique_lock lk(ctx.m);
                ctx.cv.wait_for(lk, std::chrono::seconds(2), [&] { return ctx.closed; });   // the callback no longer touches ctx after this
            }
            if (con) WinHttpCloseHandle(con);
            WinHttpCloseHandle(ses);
            if (error) r.error = error;
            if (r.error == "network" && token.load() != mine) r.error = "aborted";
            return r;
        };
        if (!req) return finish("network");
        // Refused by a Windows without the option (ERROR_WINHTTP_INVALID_OPTION): the system's own choice stays, checks unchanged.
        if (!ipv4.empty()) WinHttpSetOption(req, WINHTTP_OPTION_RESOLUTION_HOSTNAME, const_cast<wchar_t*>(ipv4.c_str()), static_cast<DWORD>(ipv4.size() * sizeof(wchar_t)));
        const DWORD_PTR context = reinterpret_cast<DWORD_PTR>(new std::shared_ptr<Ctx>(owner));   // released by HANDLE_CLOSING of this request
        WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, const_cast<DWORD_PTR*>(&context), sizeof context);
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
        auto arm = [&] { std::lock_guard lk(ctx.m); ctx.event = 0; };
        // Waits for the operation `want`; nullptr = done, else the kind of error. Looks at the abort and the deadline every 50 ms.
        auto await = [&](DWORD want) -> const char* {
            std::unique_lock lk(ctx.m);
            for (;;) {
                if (ctx.event == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) return ctx.error == ERROR_WINHTTP_TIMEOUT ? "timeout" : "network";
                if (ctx.event == want) return nullptr;
                if (token.load() != mine) return "aborted";
                if (Clock::now() > deadline) return "timeout";
                ctx.cv.wait_for(lk, std::chrono::milliseconds(50));
            }
        };
        auto lastError = [] { return GetLastError() == ERROR_WINHTTP_TIMEOUT ? "timeout" : "network"; };
        const wchar_t* header = post ? L"Content-Type: application/json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS;
        const DWORD len = static_cast<DWORD>(post ? body.size() : 0);
        arm();
        if (!WinHttpSendRequest(req, header, post ? static_cast<DWORD>(-1) : 0, post ? ctx.sendBody.data() : WINHTTP_NO_REQUEST_DATA, len, len, context)) return finish(lastError());
        if (const char* e = await(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE)) return finish(e);
        arm();
        if (!WinHttpReceiveResponse(req, nullptr)) return finish(lastError());
        if (const char* e = await(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)) return finish(e);
        DWORD status = 0, size = sizeof status;
        if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return finish("network");
        r.status = static_cast<int>(status);
        for (;;) {
            arm();
            if (!WinHttpQueryDataAvailable(req, nullptr)) return finish(lastError());
            if (const char* e = await(WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE)) return finish(e);
            const DWORD avail = static_cast<DWORD>(std::min<DWORD_PTR>(ctx.info, ctx.buf.size()));
            if (ctx.info == 0) break;
            if (r.body.size() + avail > lobbyMaxAnswerBytes) return finish("too_long");
            arm();
            if (!WinHttpReadData(req, ctx.buf.data(), avail, nullptr)) return finish(lastError());
            if (const char* e = await(WINHTTP_CALLBACK_STATUS_READ_COMPLETE)) return finish(e);
            r.body.append(ctx.buf.data(), std::min<DWORD>(avail, static_cast<DWORD>(ctx.info)));
        }
        return finish(nullptr);
    }
#else
    void abort() { ++token; }
    struct Ctx { std::string* body; bool tooLong = false; std::atomic<std::uint64_t>* token; std::uint64_t mine; };
    static std::size_t write(char* p, std::size_t sz, std::size_t n, void* user) {
        auto* c = static_cast<Ctx*>(user);
        if (c->body->size() + sz * n > lobbyMaxAnswerBytes) { c->tooLong = true; return 0; }
        c->body->append(p, sz * n);
        return sz * n;
    }
    static int progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        auto* c = static_cast<Ctx*>(user);
        return c->token->load() != c->mine;   // called at least once a second: cancel within 1 s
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
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, u.https ? "https" : "http");
#else
        curl_easy_setopt(c, CURLOPT_PROTOCOLS, u.https ? CURLPROTO_HTTPS : CURLPROTO_HTTP);
#endif
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, static_cast<long>(timeoutSec) * 1000);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeoutSec) * 1000);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, &Http::write);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, &Http::progress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, &ctx);
        const CURLcode rc = curl_easy_perform(c);
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = static_cast<int>(status);
        if (rc != CURLE_OK) {
            r.error = ctx.tooLong ? "too_long" : token.load() != mine ? "aborted" : rc == CURLE_OPERATION_TIMEDOUT ? "timeout" : "network";
        }
        curl_slist_free_all(headers);
        curl_easy_cleanup(c);
        return r;
    }
#endif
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
        if (fresh.empty()) return;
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
        nextAllowed_ = Clock::now() + std::chrono::seconds(std::min(60, 2 << std::min(reregs_++, 5)));   // a game forgotten again and again is not registered in a loop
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
        if ((jobs_.empty() || jobs_.front().kind != Job::Kind::Close) && Clock::now() < nextAllowed_) {
            cv_.wait_until(lk, nextAllowed_);
            continue;
        }
        Job job;
        if (!jobs_.empty()) {
            job = std::move(jobs_.front());
            jobs_.pop_front();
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
        // The peer's public IP is unknown until the service answers.
        o = {{"v", 1}, {"proto", h.proto}, {"build", h.build}, {"name", textOf(h.name, 24)}, {"mission", textOf(h.mission, 64)}, {"title", textOf(h.title, 48)},
             {"mods", h.mods.empty() ? std::string(16, '0') : h.mods}, {"private", h.isPrivate}, {"port", h.port}, {"local", json::array()}};
        path = "/v1/games";
        break;
    }
    case Job::Kind::Join: {
        const auto& j = job.join;
        o = {{"v", 1}, {"proto", j.proto}, {"build", j.build}, {"port", j.port}, {"local", json::array()}};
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
        break;
    }
    emit(job, std::move(e), -1);
}
}
