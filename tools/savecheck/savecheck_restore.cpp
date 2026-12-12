// WHAT: headless owner-save restore check. Runs the game's own pure restore rule (code/inventory_restore.h, decide/Report/noticeText) over
// the candidate list and saved entries that savecheck_catalog.py extracted from the save and the mod data. CPU only, std only: no engine,
// no window, no GPU. Build: clang++ -std=c++20 -I<dir holding inventory_restore.h> savecheck_restore.cpp -o savecheck_restore
// Input (tab separated, one record per line):  S <save>  |  C <pack> <chassis path> <variant> <designer 0/1>  |  E <idx> <chassis> <pack or "-"> <variant> <designer -1/0/1>
// Output: one "R <save> <idx> <exact|stock|dropped> <label>" per entry and one "N <save> <entries> <loaded> <notice text>" per save.
#include <cstdio>
#include <iostream>
#include <sstream>
#include "inventory_restore.h"

namespace ir = mc2::inventory_restore;

static std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) { if (c == '\t') { out.push_back(cur); cur.clear(); } else cur += c; }
    out.push_back(cur);
    return out;
}

struct SaveRun {
    std::string name;
    std::vector<ir::Candidate> cands;
    ir::Report report;
};

static void finish(SaveRun& run, bool open) {
    if (!open) return;
    std::printf("N\t%s\t%ld\t%ld\t%s\n", run.name.c_str(), run.report.inventoryEntries, run.report.loaded, ir::noticeText(run.report).c_str());
}

int main() {
    SaveRun run;
    bool open = false;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto f = split(line);
        if (f.empty() || f[0].empty()) continue;
        if (f[0] == "S") {
            finish(run, open);
            run = SaveRun{};
            run.name = f.size() > 1 ? f[1] : "";
            open = true;
        } else if (f[0] == "C" && f.size() >= 5) {
            run.cands.push_back({f[1], f[2], f[3], f[4] == "1"});
        } else if (f[0] == "E" && f.size() >= 6) {
            ir::Saved s;
            s.chassis = f[2];
            if (f[3] != "-") s.pack = f[3];
            s.variant = f[4];
            if (f[5] == "0" || f[5] == "1") s.designer = f[5] == "1";
            const ir::Decision d = ir::decide(s, run.cands);
            const std::string label = s.variant + " (" + (s.chassis.empty() ? std::string("unknown chassis") : ir::chassisStem(s.chassis)) + ")";
            ++run.report.inventoryEntries;
            const char* kind = "dropped";
            if (d.kind == ir::Match::Dropped) run.report.dropped.push_back(label);
            else { ++run.report.loaded; kind = d.kind == ir::Match::Exact ? "exact" : "stock"; if (d.kind == ir::Match::StockFallback) run.report.replaced.push_back(label); }
            std::printf("R\t%s\t%s\t%s\t%s\n", run.name.c_str(), f[1].c_str(), kind, label.c_str());
        }
    }
    finish(run, open);
    return 0;
}
