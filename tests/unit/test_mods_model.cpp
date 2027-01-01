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

TEST_CASE("mods model/minGameVersion: absent, equal, older, newer, numeric compare, bad forms") {
    const auto problem = [](const std::string& field) {
        const auto manifest = nlohmann::json::parse("{\"id\":\"m\"" + field + "}");
        return packProblem(manifest, true, true, false, "m");
    };
    const auto saved = runningGameVersion;
    runningGameVersion = "0.2.9";
    CHECK(problem("").empty());
    CHECK(problem(",\"minGameVersion\":\"0.2.9\"").empty());
    CHECK(problem(",\"minGameVersion\":\"0.1.0\"").empty());
    CHECK(problem(",\"minGameVersion\":\"0.3.0\"") == "Needs game version 0.3.0 or newer; this is 0.2.9.");
    CHECK(problem(",\"minGameVersion\":\"0.2.10\"").starts_with("Needs game version 0.2.10"));
    runningGameVersion = "0.2.10";
    CHECK(problem(",\"minGameVersion\":\"0.2.9\"").empty());
    CHECK(problem(",\"minGameVersion\":2").starts_with("Invalid mod.json: minGameVersion"));
    CHECK(problem(",\"minGameVersion\":\"0.2\"").starts_with("Invalid mod.json: minGameVersion"));
    runningGameVersion = "";
    CHECK(problem(",\"minGameVersion\":\"9.0.0\"").empty());
    runningGameVersion = saved;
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
    const modsmodel::Writer writer = [](const std::vector<std::pair<std::string, std::string>>& v) { written = v; return true; };
    CHECK(modsmodel::saveTexturePack(writer, rows, "camp", "tex-lo,addon", "tex-hi"));
    REQUIRE(written.size() == 2);
    CHECK(written[0] == std::pair<std::string, std::string>{"ActiveMod", "camp"});
    CHECK(written[1] == std::pair<std::string, std::string>{"ModDeps", "addon,tex-hi"});
    CHECK_FALSE(modsmodel::saveGeneratedDefinitions(nullptr, true));   // no writer installed
}

// Astra #113: a texture pack with a validation error (or an id that cannot be one dependency) must not be selectable.
TEST_CASE("mods model: invalid texture packs are not selectable") {
    const fs::path root = fs::temp_directory_path() / "mc2_mods_model_selectable" / "mods";
    fs::remove_all(root.parent_path());
    put(root / "ok" / "mod.json", "{\"id\":\"ok\",\"type\":\"assets\",\"radioGroup\":\"texture-quality\"}");
    put(root / "ok" / "data" / "x.txt", "x");
    put(root / "foo,bar" / "mod.json", "{\"id\":\"foo,bar\",\"type\":\"assets\",\"radioGroup\":\"texture-quality\"}");
    put(root / "foo,bar" / "data" / "x.txt", "x");
    put(root / "broken" / "mod.json", "{\"id\":\"broken\",\"type\":");
    put(root / "broken" / "data" / "x.txt", "x");
    const auto rows = modsmodel::listPacks(root, "");
    CHECK(row(rows, "ok").selectableTexture());
    CHECK_FALSE(row(rows, "foo,bar").selectableTexture());
    modsmodel::PackRow failing;
    failing.id = "bad"; failing.group = modsmodel::kTextureGroup; failing.status = "Problem";
    CHECK_FALSE(failing.selectableTexture());
    fs::remove_all(root.parent_path());
}
