// System check: the ten rows a player can act on and their sentences (pure, standard library only).
// A row warns only when one sentence tells the player what to do; a row with no cure has no sentence.
#pragma once
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace mc2::syscheck {

struct Facts {
    std::string cardName;
    double cardMemoryGB = 0.0;
    bool softwareRenderer = false;
    std::string driverName;
    std::string driverVersion;
    std::string driverMaker;              // where to get a newer driver
    std::string vulkanVersion;
    std::vector<std::string> missingFeatures;
    std::string presetName;
    double presetNeedGB = 0.0;            // card memory the chosen preset needs
    std::string lowerPreset;              // empty when the lowest preset is already chosen
    double memoryGB = 0.0;
    double freeDiskGB = 0.0;              // on the disk the game lives on
    bool folderWritable = true;
    std::string protonVersion;            // empty = not run under Proton or Wine
    std::string firstBadFile;             // first base-pack file missing or of the wrong size; empty = complete
    int folderPathLength = 0;             // letters
    bool folderInSyncOrTemp = false;      // inside OneDrive or a temp folder
};

struct Row {
    std::string name;
    std::string found;
    std::string warning;                  // empty = fine
};

// Each entry is added when a report proves a failure. Drivers as "<name> <version>", Proton as the version text.
struct KnownBad {
    std::vector<std::string> drivers;
    std::vector<std::string> proton;
};
inline const std::vector<std::string> kKnownBadDrivers{};
inline const std::vector<std::string> kKnownBadProton{};

// Limits are "under": exactly the limit is fine.
constexpr double kMinMemoryGB = 8.0;
constexpr double kMinFreeDiskGB = 2.0;
constexpr int kMaxPathLength = 150;       // the import fails from 194 letters on; 150 leaves room for a mod's folders

inline std::string gb(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    std::string s = buf;
    if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) s.resize(s.size() - 2);
    return s + " GB";
}

inline bool listed(const std::vector<std::string>& list, const std::string& entry) {
    return std::find(list.begin(), list.end(), entry) != list.end();
}

inline std::vector<Row> rows(const Facts& f, const KnownBad& bad = {kKnownBadDrivers, kKnownBadProton}) {
    std::vector<Row> r;
    auto add = [&r](const char* name, std::string found, bool warns, std::string sentence) {
        r.push_back({name, std::move(found), warns ? std::move(sentence) : std::string()});
    };

    add("Graphics card", f.cardName + ", " + gb(f.cardMemoryGB), f.softwareRenderer,
        "The game runs without your graphics card (" + f.cardName + "). Install the driver of your card.");

    const std::string driver = f.driverName + " " + f.driverVersion;
    add("Driver", driver, listed(bad.drivers, driver),
        "This driver version failed in our tests. Install a newer one from "
            + (f.driverMaker.empty() ? std::string("the maker of your card") : f.driverMaker) + ".");

    std::string features;
    for (const auto& m : f.missingFeatures) features += (features.empty() ? "" : ", ") + m;
    add("Vulkan", f.vulkanVersion, !f.missingFeatures.empty(),
        "Your card or driver lacks " + features
            + ". Update the driver. If it is the newest, this card cannot run the game.");

    std::string cardSentence = f.presetName + " needs about " + gb(f.presetNeedGB) + " of card memory, this card has "
        + gb(f.cardMemoryGB) + ".";
    if (!f.lowerPreset.empty()) cardSentence += " Choose " + f.lowerPreset + " in OPTIONS, Graphics.";
    add("Card memory", gb(f.cardMemoryGB) + ", " + f.presetName, f.presetNeedGB > f.cardMemoryGB, cardSentence);

    add("Memory", gb(f.memoryGB), f.memoryGB < kMinMemoryGB,
        "Little memory: close other programs before a long mission.");

    add("Free disk", gb(f.freeDiskGB), f.freeDiskGB < kMinFreeDiskGB,
        "Less than 2 GB free on the game's disk. Saves, updates and imports need room.");

    add("Game folder", f.folderWritable ? "writable" : "not writable", !f.folderWritable,
        "The game folder cannot be written. Updates, imports and mods will fail. "
        "Move the game out of Program Files, for example to C:\\Games\\MC2.");

    add("Proton or Wine", f.protonVersion.empty() ? "not used" : f.protonVersion,
        !f.protonVersion.empty() && listed(bad.proton, f.protonVersion),
        "This Proton version froze while loading in our tests. Choose another one in Steam, or use the Linux package.");

    add("Game files", f.firstBadFile.empty() ? "complete" : f.firstBadFile, !f.firstBadFile.empty(),
        f.firstBadFile + " is missing or damaged. Unpack both base zips again, or press UPDATE.");

    add("Folder path", std::to_string(f.folderPathLength) + " letters",
        f.folderPathLength > kMaxPathLength || f.folderInSyncOrTemp,
        "The game's folder path is long or inside OneDrive. Imports and mods can fail. "
        "Move the game, for example to C:\\Games\\MC2.");
    return r;
}

inline std::string verdict(const std::vector<Row>& rs) {
    const auto n = std::count_if(rs.begin(), rs.end(), [](const Row& x) { return !x.warning.empty(); });
    if (n == 0) return "System check: all fine";
    return "System check: " + std::to_string(n) + (n == 1 ? " warning" : " warnings");
}

}  // namespace mc2::syscheck
