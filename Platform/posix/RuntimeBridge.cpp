#include "runtime_bridge.h"
#include "runtime_bridge_protocol.h"
#include "../../3rdparty/include/nlohmann/json.hpp"
#include "../../GameOS/include/build_identity.h"
#include "diagnostic_trace.h"
#include "../../Gates/gate_cold.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <vector>
#include <thread>

// Same v1 loop as Platform/win32/RuntimeBridge.cpp over BSD sockets. The game only connects out
// to loopback and never listens.
namespace mc2::bridge {
using Json = nlohmann::json;
namespace {
using Clock = std::chrono::steady_clock;
#ifdef MSG_NOSIGNAL
constexpr int sendFlags = MSG_NOSIGNAL;
#else
constexpr int sendFlags = 0; // macOS: SO_NOSIGPIPE is set on the socket instead
#endif
Json controlJson() {
    auto& state = control();
    return {{"paused", state.paused()}, {"ticks", state.ticks()}, {"pending_steps", state.pendingSteps()},
            {"speed", state.lastSpeed()}};
}
struct Transport {
    std::atomic<bool> stop{false};
    std::atomic<double> hz{0};
    std::atomic<uint64_t> dropped{0};
    std::mutex mutex;
    std::string state, movers;
    std::thread thread;
    Clock::time_point next{}; // main thread only
    ~Transport() { close(); }
    void close() {
        stop = true;
        if (thread.joinable()) thread.join();
    }
    // Returns true when the socket is ready; error and hang-up count as ready so the next call reports them.
    // Never waits past `deadline`, and a wakeup that lands after it does not count.
    bool wait(int socket, bool writing, Clock::time_point deadline) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0) return false;
        pollfd entry{socket, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
        return poll(&entry, 1, static_cast<int>(left < 100 ? left : 100)) > 0 && Clock::now() < deadline;
    }
    // One deadline covers a whole frame (header and body), so fragmenting it cannot stretch the limit.
    bool transfer(int socket, char* data, size_t bytes, bool writing, Clock::time_point deadline) {
        size_t offset = 0;
        while (offset < bytes && !stop && Clock::now() < deadline) {
            if (!wait(socket, writing, deadline)) continue;
            ssize_t count = writing ? send(socket, data + offset, bytes - offset, sendFlags)
                                    : recv(socket, data + offset, bytes - offset, 0);
            if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
            if (count <= 0) return false;
            offset += static_cast<size_t>(count);
        }
        return offset == bytes;
    }
    bool sendJson(int socket, const Json& message) {
        auto body = message.dump(-1, ' ', false, Json::error_handler_t::replace);
        if (body.empty() || body.size() > maxFrameBytes) return false;
        auto header = frameHeader(static_cast<uint32_t>(body.size()));
        const auto deadline = Clock::now() + std::chrono::seconds(2);
        return transfer(socket, reinterpret_cast<char*>(header.data()), header.size(), true, deadline) &&
               transfer(socket, body.data(), body.size(), true, deadline);
    }
    // nlohmann::json parse, dump and destruction recurse on nesting; refuse deep input before any of them.
    static bool shallow(const std::string& body) {
        constexpr int maxDepth = 16;
        int depth = 0;
        bool quoted = false, escaped = false;
        for (char c : body) {
            if (quoted) {
                if (escaped) escaped = false;
                else if (c == '\\') escaped = true;
                else if (c == '"') quoted = false;
            } else if (c == '"') quoted = true;
            else if (c == '{' || c == '[') { if (++depth > maxDepth) return false; }
            else if (c == '}' || c == ']') --depth;
        }
        return true;
    }
    bool receive(int socket, Json& message) {
        unsigned char header[4];
        const auto deadline = Clock::now() + std::chrono::seconds(2);
        if (!transfer(socket, reinterpret_cast<char*>(header), 4, false, deadline)) return false;
        auto size = frameSize(header);
        if (size == 0 || size > maxFrameBytes) return false;
        std::string body(size, '\0');
        if (!transfer(socket, body.data(), body.size(), false, deadline) || !shallow(body)) return false;
        message = Json::parse(body, nullptr, false);
        return !message.is_discarded() && message.is_object();
    }
    void run(unsigned short port, std::string session) {
        // Initial connection plus exactly one reconnect; no network retry loop on the sim thread.
        for (int attempt = 0; attempt < 2 && !stop; ++attempt) {
            int socket = ::socket(AF_INET, SOCK_STREAM, 0);
            if (socket < 0) break;
            const int flags = fcntl(socket, F_GETFL, 0);
            if (flags < 0 || fcntl(socket, F_SETFL, flags | O_NONBLOCK) != 0) { ::close(socket); break; }
#ifdef SO_NOSIGPIPE
            int on = 1;
            setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = htons(port);
            int connected = connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address));
            bool live = connected == 0;
            if (!live && errno == EINPROGRESS) {
                const auto deadline = Clock::now() + std::chrono::seconds(2);
                while (!stop && Clock::now() < deadline && !live) {
                    if (!wait(socket, true, deadline)) continue;
                    int error = 0;
                    socklen_t length = sizeof(error);
                    live = getsockopt(socket, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && !error;
                    break;
                }
            }
            if (live) live = sendJson(socket, {{"version", 1}, {"type", "hello"}, {"session", session},
                                             {"read_only", false}, {"control", {"pause", "resume", "step", "set_speed", "line"}},
                                             {"build_id", std::string(MC2_BUILD_GIT_SHA)}});
            Subscription subscription;
            // Requests whose result goes out later as its own message, keyed by the command's seq.
            std::map<uint64_t, Json> lineSeq;
            std::deque<std::pair<uint64_t, Json>> stepWaits;   // {step goal, seq}
            uint64_t nextLineId = 1;
            bool cancelWaits = false;
            if (live) std::printf("[BRIDGE v0] ev=session.hello protocol=1\n");
            while (live && !stop) {
                pollfd entry{socket, POLLIN, 0};
                int ready = poll(&entry, 1, 20);
                if (ready < 0 && errno != EINTR) break;
                if (ready > 0) {
                    Json message;
                    if (!receive(socket, message)) break;
                    // Wrong session/version is fatal.
                    if (!message.contains("version") || message["version"] != 1 ||
                        !message.contains("session") || message["session"] != session) break;
                    Json reply = {{"version", 1}, {"session", session}, {"seq", message.value("seq", Json(nullptr))}};
                    if (message.contains("type") && message["type"] == "command") {
                        // Enum-dispatched sim control; anything unparsed is an error reply, never executed.
                        const auto parsed = parseCommand(message.dump(), session);
                        std::string_view refused = "not_paused";
                        bool done = false;
                        if (parsed.command && parsed.command->kind == CommandKind::Line) {
                            refused = control().postLine(nextLineId, parsed.command->text);
                            done = refused.empty();
                            if (done) lineSeq[nextLineId++] = reply["seq"];
                        } else {
                            done = parsed.command && control().apply(*parsed.command);
                            if (done && parsed.command->kind == CommandKind::Step)
                                stepWaits.emplace_back(control().stepGoal(), reply["seq"]);
                            if (done && parsed.command->kind == CommandKind::Resume) cancelWaits = true;
                        }
                        reply["type"] = done ? "ack" : "nack";
                        if (parsed.command) reply["command"] = std::string(commandName(parsed.command->kind));
                        if (!done) reply["error"] = std::string(parsed.command ? refused : parsed.error);
                        if (mc2_diag::tagRequested("BRIDGE"))
                            std::printf("[BRIDGE v0] ev=command.%s cmd=%s\n", done ? "ack" : "nack",
                                        parsed.command ? std::string(commandName(parsed.command->kind)).c_str() : "?");
                    } else {
                        const auto next = subscribe(message.dump(), session);
                        const bool accepted = next.has_value();
                        if (accepted) {
                            subscription = *next;
                            hz = (subscription.state || subscription.movers) ? subscription.hz : 0;
                        }
                        reply["type"] = accepted ? "ack" : "nack";
                        if (!accepted) reply["error"] = "bad_message";
                    }
                    reply["control"] = controlJson();
                    live = sendJson(socket, reply);
                }
                auto note = [&](const char* type, const Json& seq) {
                    return Json{{"version", 1}, {"type", type}, {"session", session}, {"seq", seq},
                                {"tick", control().ticks()}};
                };
                if (cancelWaits) {   // a resume drops the steps and lines that never ran
                    cancelWaits = false;
                    std::vector<uint64_t> dropped;
                    control().dropLines(dropped);
                    for (const auto id : dropped) {
                        auto message = note("line", lineSeq[id]);
                        message["result"] = "cancelled";
                        lineSeq.erase(id);
                        if (live) live = sendJson(socket, message);
                    }
                    for (const auto& wait : stepWaits) {
                        auto message = note("stepped", wait.second);
                        message["cancelled"] = true;
                        if (live) live = sendJson(socket, message);
                    }
                    stepWaits.clear();
                }
                for (LineAnswer answer; live && control().takeAnswer(answer);) {
                    auto message = note("line", lineSeq[answer.id]);
                    message["result"] = answer.result; message["note"] = answer.note; message["extra"] = answer.extra;
                    lineSeq.erase(answer.id);
                    live = sendJson(socket, message);
                }
                while (live && !stepWaits.empty() && control().stepsRun() >= stepWaits.front().first) {
                    live = sendJson(socket, note("stepped", stepWaits.front().second));
                    stepWaits.pop_front();
                }
                std::string snapshot, transforms;
                {
                    std::lock_guard lock(mutex);
                    snapshot.swap(state); transforms.swap(movers);
                }
                auto emit = [&](std::string_view stream, std::string_view body) {
                    auto payload = Json::parse(body.begin(), body.end(), nullptr, false);
                    if (payload.is_discarded()) return false;
                    return sendJson(socket, {{"version", 1}, {"type", "telemetry"}, {"session", session},
                        {"stream", stream}, {"dropped", dropped.load()}, {"control", controlJson()},
                        {"data", std::move(payload)}});
                };
                if (live && subscription.state && !snapshot.empty()) live = emit("runtime.observation", snapshot);
                if (live && subscription.movers && !transforms.empty()) live = emit("mover.transform", transforms);
            }
            hz = 0;
            ::close(socket);
            // A controller that is gone must not leave the battle frozen or its steps queued.
            control().apply({CommandKind::Resume});
            { std::vector<uint64_t> dropped; control().dropLines(dropped); }
            for (LineAnswer answer; control().takeAnswer(answer);) {}
            std::printf("[BRIDGE v0] ev=session.degraded protocol=1\n");
        }
    }
};
Transport& transport() { static Transport value; return value; }
} // namespace

bool configured() {
    static const bool value = [] {
        const auto port = mc2::gate::get<"MC2_BRIDGE_PORT">();
        return mc2::gate::get<"MC2_BRIDGE">() && port > 0 && port <= 65535 &&
               validSession(mc2::gate::str<"MC2_BRIDGE_SESSION">());
    }();
    return value;
}
bool sampleDue() {
    if (!configured()) return false;
    auto& value = transport();
    if (!value.thread.joinable() && !value.stop) {
        const auto port = static_cast<unsigned short>(mc2::gate::get<"MC2_BRIDGE_PORT">());
        auto session = mc2::gate::str<"MC2_BRIDGE_SESSION">();
        try {
            value.thread = std::thread([&value, port, session] {
                try { value.run(port, session); }
                catch (...) { value.hz = 0; } // Diagnostics must never terminate the game.
            });
        } catch (...) { value.stop = true; }
    }
    const auto now = Clock::now();
    const double hz = value.hz.load();
    if (hz <= 0 || now < value.next) return false;
    value.next = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / hz));
    return true;
}
void publish(std::string snapshot, std::string movers) {
    auto& value = transport();
    std::unique_lock lock(value.mutex, std::try_to_lock);
    if (!lock || snapshot.size() > maxFrameBytes || movers.size() > maxFrameBytes) { ++value.dropped; return; }
    if (!value.state.empty()) ++value.dropped;
    value.state = std::move(snapshot);
    value.movers = std::move(movers);
}
void shutdown() { if (configured()) transport().close(); }
} // namespace mc2::bridge
