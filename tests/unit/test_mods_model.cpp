#include "doctest.h"
#include "../../GuiRuntime/ModsModel.h"
#include <filesystem>
#include <fstream>

namespace {
namespace fs = std::filesystem;
using namespace PlayerFrontEnd;
void put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
const modsmodel::PackRow& row(const std::vector<modsmodel::PackRow>& rows, const std::string& id) {
    for (const auto& r : rows) if (r.id == id) return r;
    FAIL("missing row " << id);
    return rows.front();
}
}

// Trigger: GuiRuntime/ModsModel.h, GuiRuntime/PlayerSettings.h packProblem, the options panel and main-menu Mods window.
TEST_CASE("mods model/pack status: valid, bad manifest, legacy FST") {
    const fs::path root = fs::temp_directory_path() / "mc2_mods_model_fixture" / "mods";
    fs::remove_all(root.parent_path());
    put(root / "good" / "mod.json", "{\"id\":\"good\",\"type\":\"assets\"}");
    put(root / "good" / "data" / "x.txt", "x");
    put(root / "bad" / "mod.json", "{\"id\":\"bad\",\"type\":");
    put(root / "bad" / "data" / "x.txt", "x");
    put(root / "legacy" / "data" / "x.txt", "x");
    put(root / "legacy" / "old.fst", "x");
    const auto rows = modsmodel::listPacks(root, "good");
    CHECK(row(rows, "good").status.empty());
    CHECK(row(rows, "good").enabled);
    CHECK(row(rows, "bad").status.starts_with("Invalid mod.json"));
    CHECK(row(rows, "legacy").status.starts_with("Legacy FST"));
    CHECK_FALSE(row(rows, "legacy").enabled);
    fs::remove_all(root.parent_path());
}

TEST_CASE("mods model/texture pack pick rewrites deps and saves") {
    std::vector<modsmodel::PackRow> rows(3);
    rows[0].id = "tex-lo"; rows[0].group = "texture-quality";
    rows[1].id = "tex-hi"; rows[1].group = "texture-quality";
    rows[2].id = "addon";
    CHECK(modsmodel::texturePackIn(rows, "addon,tex-lo") == "tex-lo");
    CHECK(modsmodel::depsWithTexturePack(rows, "addon,tex-lo", "tex-hi") == "addon,tex-hi");
    CHECK(modsmodel::depsWithTexturePack(rows, "addon,tex-lo", "") == "addon");
    static std::vector<std::pair<std::string, std::string>> written;
    saveContentSettings = [](const std::vector<std::pair<std::string, std::string>>& v) { written = v; return true; };
    CHECK(modsmodel::saveTexturePack(rows, "camp", "tex-lo,addon", "tex-hi"));
    saveContentSettings = nullptr;
    REQUIRE(written.size() == 2);
    CHECK(written[0] == std::pair<std::string, std::string>{"ActiveMod", "camp"});
    CHECK(written[1] == std::pair<std::string, std::string>{"ModDeps", "addon,tex-hi"});
    CHECK_FALSE(modsmodel::saveGeneratedDefinitions(true));   // no writer installed
}
