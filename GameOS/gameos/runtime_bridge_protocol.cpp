#include "runtime_bridge_protocol.h"
#include "../../3rdparty/include/nlohmann/json.hpp"
#include <iterator>
#include <string>

namespace mc2::bridge {
std::optional<Subscription> subscribe(std::string_view text, std::string_view session) {
    const auto message = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
    if (!message.is_object() || !message.contains("version") || message["version"] != 1 ||
        !message.contains("session") || message["session"] != std::string(session) ||
        !message.contains("type") || message["type"] != "subscribe" ||
        !message.contains("hz") || !message["hz"].is_number() ||
        !message.contains("streams") || !message["streams"].is_array()) return std::nullopt;
    Subscription next;
    next.hz = message["hz"].get<double>();
    if (!std::isfinite(next.hz) || next.hz < 0.25 || next.hz > 30) return std::nullopt;
    for (const auto& stream : message["streams"]) {
        if (stream == "runtime.observation") next.state = true;
        else if (stream == "mover.transform") next.movers = true;
        else return std::nullopt;
    }
    return next;
}

std::string_view commandName(CommandKind kind) {
    constexpr std::string_view names[] = {"pause", "resume", "step", "set_speed", "line"};
    const auto index = static_cast<size_t>(kind);
    return index < std::size(names) ? names[index] : "?";
}

CommandParse parseCommand(std::string_view text, std::string_view session) {
    const auto message = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
    if (!message.is_object() || !message.contains("version") || message["version"] != 1 ||
        !message.contains("session") || message["session"] != std::string(session) ||
        !message.contains("type") || message["type"] != "command" ||
        !message.contains("cmd") || !message["cmd"].is_string()) return {std::nullopt, "bad_message"};
    const auto name = message["cmd"].get<std::string>();
    Command command;
    if (name == "pause") command.kind = CommandKind::Pause;
    else if (name == "resume") command.kind = CommandKind::Resume;
    else if (name == "step") {
        command.kind = CommandKind::Step;
        if (!message.contains("n") || !message["n"].is_number_integer()) return {std::nullopt, "bad_argument"};
        const auto steps = message["n"].get<long long>();
        if (steps < 1 || steps > maxStepsPerCommand) return {std::nullopt, "bad_argument"};
        command.steps = static_cast<int>(steps);
    } else if (name == "set_speed") {
        command.kind = CommandKind::SetSpeed;
        if (!message.contains("speed") || !message["speed"].is_number()) return {std::nullopt, "bad_argument"};
        const double speed = message["speed"].get<double>();
        if (!std::isfinite(speed) || speed < minSpeed || speed > maxSpeed) return {std::nullopt, "bad_argument"};
        command.speed = static_cast<float>(speed);
    } else if (name == "line") {
        command.kind = CommandKind::Line;
        if (!message.contains("text") || !message["text"].is_string()) return {std::nullopt, "bad_argument"};
        command.text = message["text"].get<std::string>();
        if (command.text.empty() || command.text.size() > maxLineBytes) return {std::nullopt, "bad_argument"};
        for (const unsigned char c : command.text)
            if (c < 0x20 || c == 0x7f) return {std::nullopt, "bad_argument"};   // one line, nothing a console would act on
    } else return {std::nullopt, "unknown_command"};
    return {command, {}};
}

bool Control::apply(const Command& command) {
    if (command.kind == CommandKind::Pause) { paused_ = true; return true; }
    if (command.kind == CommandKind::Resume) {
        paused_ = false;
        std::lock_guard lock(lineMutex_);
        // Steps not yet taken are dropped; the ones the main thread already took still run and are counted.
        dropUntakenLocked(steps_.exchange(0));
        cancelLinesLocked();
        return true;
    }
    if (command.kind == CommandKind::Step) {
        if (!paused_) return false;
        std::lock_guard lock(lineMutex_);
        const uint64_t id = nextId_++;
        stepQueue_.push_back({id, static_cast<uint32_t>(command.steps), false});
        lastStepId_ = id;
        busy_ = true;
        steps_ += static_cast<uint32_t>(command.steps);
        return true;
    }
    if (command.kind == CommandKind::SetSpeed) { speed_ = command.speed; return true; }
    return false;
}
bool Control::paused() const { return paused_.load(); }
int Control::takeSteps(int most) {
    uint32_t have = steps_.load();
    while (have > 0) {
        const uint32_t take = have < static_cast<uint32_t>(most) ? have : static_cast<uint32_t>(most);
        if (steps_.compare_exchange_weak(have, have - take)) return static_cast<int>(take);
    }
    return 0;
}
bool Control::takeSpeed(float& speed) {
    const float queued = speed_.exchange(0.0f);
    if (queued <= 0.0f) return false;
    speed = queued;
    lastSpeed_ = queued;
    return true;
}
void Control::noteTicks(int count) { if (count > 0) ticks_ += static_cast<uint64_t>(count); }
uint64_t Control::ticks() const { return ticks_.load(); }
float Control::lastSpeed() const { return lastSpeed_.load(); }
uint32_t Control::pendingSteps() const { return steps_.load(); }
uint64_t Control::lastStepId() const { return lastStepId_.load(); }
// Finished requests leave the queue oldest first, so results come in the order the commands were accepted.
void Control::flushStepsLocked() {
    while (!stepQueue_.empty() && stepQueue_.front().left == 0) {
        stepDone_.push_back({stepQueue_.front().id, stepQueue_.front().cancelled});
        stepQueue_.pop_front();
    }
    busy_ = !stepQueue_.empty() || !lines_.empty();
}
void Control::settleStepsLocked(uint32_t count, bool cancelled) {
    for (auto& request : stepQueue_) {
        if (count == 0) break;
        const uint32_t take = request.left < count ? request.left : count;
        request.left -= take;
        count -= take;
        if (cancelled && take > 0) request.cancelled = true;
    }
    flushStepsLocked();
}
// The newest requests lose their not-yet-taken steps: the queue's tail is what steps_ still holds.
void Control::dropUntakenLocked(uint32_t count) {
    for (auto it = stepQueue_.rbegin(); count > 0 && it != stepQueue_.rend(); ++it) {
        const uint32_t take = it->left < count ? it->left : count;
        it->left -= take;
        count -= take;
        if (take > 0) it->cancelled = true;
    }
    flushStepsLocked();
}
void Control::cancelLinesLocked() {
    for (auto& line : lines_) answers_.push_back({line.first, "cancelled", {}, {}});
    lines_.clear();
    busy_ = !stepQueue_.empty();
}
void Control::noteStepRan() {
    std::lock_guard lock(lineMutex_);
    settleStepsLocked(1, false);
}
void Control::dropSteps(int count) {
    if (count <= 0) return;
    std::lock_guard lock(lineMutex_);
    settleStepsLocked(static_cast<uint32_t>(count), true);
}
bool Control::takeStepDone(StepDone& done) {
    std::lock_guard lock(lineMutex_);
    if (stepDone_.empty()) return false;
    done = stepDone_.front();
    stepDone_.pop_front();
    return true;
}
void Control::cancelAll() {
    if (!busy_.load() && steps_.load() == 0) return;
    std::lock_guard lock(lineMutex_);
    dropUntakenLocked(steps_.exchange(0));
    // A step the main thread took but has not run when the mission goes is dropped with it.
    settleStepsLocked(0xffffffffu, true);
    cancelLinesLocked();
}
void Control::setMissionLive(bool live) { missionLive_ = live; if (!live) cancelAll(); }
std::string_view Control::postLine(std::string_view text, uint64_t& id) {
    if (!missionLive_ || !paused_ || steps_.load() > 0) return "not_paused";
    std::lock_guard lock(lineMutex_);
    if (!stepQueue_.empty()) return "not_paused";   // a step is still running
    if (lines_.size() >= maxWaitingLines) return "busy";
    id = nextId_++;
    lines_.emplace_back(id, std::string(text));
    busy_ = true;
    return {};
}
bool Control::takeLine(uint64_t& id, std::string& text) {
    std::lock_guard lock(lineMutex_);
    if (lines_.empty()) return false;
    id = lines_.front().first;
    text = std::move(lines_.front().second);
    lines_.pop_front();
    busy_ = !stepQueue_.empty() || !lines_.empty();
    return true;
}
void Control::answerLine(uint64_t id, std::string result, std::string note, std::string extra) {
    std::lock_guard lock(lineMutex_);
    answers_.push_back({id, std::move(result), std::move(note), std::move(extra)});
}
bool Control::takeAnswer(LineAnswer& answer) {
    std::lock_guard lock(lineMutex_);
    if (answers_.empty()) return false;
    answer = std::move(answers_.front());
    answers_.pop_front();
    return true;
}
Control& control() { static Control value; return value; }
}
