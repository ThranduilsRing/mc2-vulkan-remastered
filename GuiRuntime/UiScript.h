#pragma once
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace ui_script {
struct Step { std::string op, window, item; int frames = 0; float dx = 0, dy = 0; };
struct Script { std::vector<Step> steps; std::string error; };
// One command per line; quoted strings preserve spaces and ImGui ## IDs.
inline Script parse(std::istream& input) {
    std::vector<Step> parsed;
    std::string line;
    int number = 0;
    while (std::getline(input, line)) {
        ++number;
        std::istringstream row(line);
        Step step;
        if (!(row >> step.op) || step.op[0] == '#') continue;
        bool ok = false;
        if (step.op == "click") ok = static_cast<bool>(row >> std::quoted(step.window) >> std::quoted(step.item));
        else if (step.op == "drag") ok = static_cast<bool>(row >> std::quoted(step.window) >> std::quoted(step.item) >> step.dx >> step.dy);
        else if (step.op == "wheel") ok = static_cast<bool>(row >> step.dx >> step.dy >> step.frames);  // x y notches: park the cursor, scroll
        else if (step.op == "resize") ok = static_cast<bool>(row >> step.dx >> step.dy) && step.dx >= 320 && step.dy >= 240 && step.dx <= 7680 && step.dy <= 4320;
        else if (step.op == "key" || step.op == "text" || step.op == "screenshot") ok = static_cast<bool>(row >> std::quoted(step.item));
        else if (step.op == "wait" || step.op == "command") ok = static_cast<bool>(row >> step.frames) && step.frames >= 0 && step.frames <= (step.op == "wait" ? 36000 : 65535);
        std::string extra;
        if (!ok || (row >> extra)) return {{}, "line " + std::to_string(number) + ": invalid command"};
        parsed.push_back(step);
    }
    return {std::move(parsed), {}};
}
void frame();
bool enabled();
bool active();
}
