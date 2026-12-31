#include "doctest.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "terrain_diagonal.h"
#include "terrain_stones.h"
#include "RenderCore/AirfieldWear.h"
#define WATER_CALM_FN inline
#include "shaders/vulkan/include/water_calm.slang"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace {

#ifndef MC2_REPO_ROOT
#define MC2_REPO_ROOT "."
#endif

static fs::path repoRoot() {
    if (const std::string e = mc2::gate::str<"MC2_CONTRACT_REPO_ROOT">(); !e.empty())
        return fs::path(e);
    return fs::path(MC2_REPO_ROOT);
}

static const char* kSourceDirs[] = {
    "GameOS", "mclib", "RenderCore", "RenderWorld", "GameAdapters", "code"
};

static const char* kShaderExts[] = {
    ".vert", ".frag", ".geom", ".comp", ".tesc", ".tese", ".slang"
};

static const char* kRemovedShaderFiles[] = {
    "bloom_threshold.frag", "bloom_blur.frag", "bloom.frag", "godray.frag"
};

static bool hasShaderExt(const std::string& s) {
    for (const char* e : kShaderExts) {
        const std::string ext = e;
        if (s.size() >= ext.size() &&
            s.compare(s.size() - ext.size(), ext.size(), ext) == 0)
            return true;
    }
    return false;
}

static std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static void collectShaderRefs(const std::string& text, std::set<std::string>& out) {
    size_t pos = 0;
    while ((pos = text.find('"', pos)) != std::string::npos) {
        size_t end = text.find('"', pos + 1);
        if (end == std::string::npos) break;
        std::string lit = text.substr(pos + 1, end - pos - 1);
        pos = end + 1;

        for (char& c : lit) if (c == '\\') c = '/';
        if (lit.rfind("shaders/", 0) == 0 && hasShaderExt(lit) &&
            lit.find('%') == std::string::npos)
            out.insert(lit);
    }
}

static std::set<std::string> scanSourceShaderRefs(const fs::path& root) {
    std::set<std::string> refs;
    for (const char* d : kSourceDirs) {
        fs::path dir = root / d;
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(dir, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = it->path().extension().string();
            if (ext == ".cpp" || ext == ".h" || ext == ".hpp" ||
                ext == ".cc"  || ext == ".cxx")
                collectShaderRefs(readFile(it->path()), refs);
        }
    }
    return refs;
}

TEST_CASE("shader_contract_harness/vegetation_fragment_reload_rejects_both_variants") {
    const auto infra = readFile(repoRoot() / "GameOS/gameos/vk_render_infra.cpp");
    const auto guard = infra.find("const auto moduleName = originalPath.filename();");
    const auto end = infra.find("for(const auto& name : {path, candidate})", guard);
    REQUIRE(guard != std::string::npos);
    REQUIRE(end != std::string::npos);
    const auto rejection = infra.substr(guard, end - guard);
    CHECK(rejection.find("moduleName == \"vfx_vegetation.frag.spv\" || moduleName == \"vfx_vegetation_shade.frag.spv\"") != std::string::npos);
    CHECK(rejection.find("fail(\"vegetation_fragment_requires_atomic_pair\"); return;") != std::string::npos);
    // Reject before reading a candidate or publishing any pipeline/override.
    CHECK(end < infra.find("std::ifstream in(candidate"));
    CHECK(end < infra.find("s.overrides[path]="));
    const auto owner = readFile(repoRoot() / "GameOS/gameos/vulkan_vfx_island.cpp");
    CHECK(owner.find("spv_dir() + \"vfx_vegetation.frag.spv\"") != std::string::npos);
    CHECK(owner.find("spv_dir() + \"vfx_vegetation_shade.frag.spv\"") != std::string::npos);
}

TEST_CASE("shader_contract_harness/water_raw_saddle_diagonal") {
    const auto shader = readFile(repoRoot() / "shaders/vulkan/water_geom.frag.slang");
    REQUIRE_FALSE(shader.empty());
    // Pin the shipping shader's rule, rather than duplicate its interpolation in a CPU mirror.
    CHECK(shader.find("abs(rawTR - rawBL) < abs(rawTL - rawBR)") != std::string::npos);
    CHECK(shader.find("rawTL = cliffRawHeight(p)") != std::string::npos);
    CHECK(shader.find("rawTR = cliffRawHeight(p + int2(1, 0))") != std::string::npos);
    CHECK(shader.find("rawBL = cliffRawHeight(p + int2(0, 1))") != std::string::npos);
    CHECK(shader.find("rawBR = cliffRawHeight(p + int2(1, 1))") != std::string::npos);
    CHECK(shader.find("t.x + t.y <= 1.0") != std::string::npos);
    CHECK(mc2terrain::quadSplitsTrBl(0.0f, 1.0f, 1.0f, 0.2f));
    CHECK_FALSE(mc2terrain::quadSplitsTrBl(0.0f, 1.0f, 1.0f, 0.0f));
}

TEST_CASE("shader_contract_harness/stones_lie_on_the_drawn_triangle") {
    const float h[4] = {120, 100, 100, 112};   // TL TR BL BR: splits along TR-BL
    mc2::stones::Land g;
    g.h = h; g.side = 2; g.spacing = 32; g.half = 16;
    CHECK(g.at(0, 0) == doctest::Approx(100));        // the crease; the smooth patch gives 108
    CHECK(g.at(8, -8) == doctest::Approx(106));       // u = v = 0.75, the BR triangle
    CHECK(g.at(-8, 8) == doctest::Approx(110));       // u = v = 0.25, the TL triangle
    g.spacing = 128; g.half = 64;                     // the coarse ground keeps TL-BR
    CHECK(g.at(0, 0) == doctest::Approx(116));
}

TEST_CASE("shader_contract_harness/worn_concrete_places") {
    using mc2airfield::strengthAt;
    CHECK(strengthAt("mc2_01", 3518.0f, -577.0f) == 1.0f);     // the abandoned airfield's crossing
    CHECK(strengthAt("MC2_16", -3100.0f, 4500.0f) == 1.0f);    // north base, any case of the name
    CHECK(strengthAt("mc2_16", -4500.0f, -1100.0f) == 1.0f);   // west base
    CHECK(strengthAt("mc2_16", -250.0f, -4400.0f) == 0.25f);    // south base: no crumbled cement
    CHECK(strengthAt("mc2_16", 5300.0f, 400.0f) == 0.25f);      // east base
    CHECK(strengthAt("mc2_14", -380.0f, 0.0f) == 1.0f);
    CHECK(strengthAt("mc2_11", 1400.0f, -3900.0f) == 1.0f);
    CHECK(strengthAt("mc2_m04", 570.0f, 190.0f) == 1.0f);
    CHECK(strengthAt("mc2_m05", 60.0f, 60.0f) == 1.0f);
    CHECK(strengthAt("mc2_06", -1800.0f, -4300.0f) == 0.5f);   // Base Delta 5
    CHECK(strengthAt("mc2_06", 1300.0f, 3900.0f) == 0.25f);     // its far checkpoint
    CHECK(strengthAt("mc2_22", 4300.0f, 2900.0f) == 0.25f);     // the palace is lived in
    CHECK(strengthAt("", 0.0f, 0.0f) == 0.25f);
}

TEST_CASE("shader_contract_harness/lakes_lie_still") {   // mission 16: the sea's wind waves drew streaks on the lakes
    CHECK(waterCalm(0.0f, 0.0f, false) == doctest::Approx(0.15f));   // lake
    CHECK(waterCalm(0.0f, 1.0f, false) == doctest::Approx(0.4f));    // river
    CHECK(waterCalm(1.0f, 0.0f, false) == doctest::Approx(1.0f));    // open sea
    CHECK(waterCalm(1.0f, 1.0f, false) == doctest::Approx(1.0f));    // river mouth in the open sea
    CHECK(waterCalm(0.0f, 0.0f, true) == doctest::Approx(1.0f));     // atoll sea
}

TEST_CASE("shader_contract_harness/referenced_shaders_exist") {
    const fs::path root = repoRoot();
    const auto refs = scanSourceShaderRefs(root);
    // GL end (lane2 s68): no source file loads a GLSL path any more, so an empty set is correct.
    // Any shaders/*.{vert,frag,...} literal that reappears must still exist on disk.
    int missing = 0;
    for (const auto& rel : refs) {
        std::error_code ec;
        if (!fs::is_regular_file(root / rel, ec)) {
            ++missing;
            FAIL_CHECK(("referenced shader missing on disk: " + rel));
        }
    }
    std::fprintf(stderr, "    referenced shaders: %zu, missing: %d\n", refs.size(), missing);
    CHECK((missing == 0));
}

TEST_CASE("shader_contract_harness/removed_postfx_absent") {
    const fs::path root = repoRoot();
    const auto refs = scanSourceShaderRefs(root);
    for (const char* removed : kRemovedShaderFiles) {
        const std::string base = removed;

        for (const auto& rel : refs) {
            const std::string fname = fs::path(rel).filename().string();
            if (fname == base)
                FAIL_CHECK((std::string("removed post-FX shader still referenced: ") + base));
        }

        std::error_code ec;
        if (fs::is_regular_file(root / "shaders" / base, ec))
            FAIL_CHECK((std::string("removed post-FX shader still on disk: ") + base));
    }
    return;
}

TEST_CASE("shader_contract_harness/shader_inventory") {
    const fs::path shaders = repoRoot() / "shaders";
    std::error_code ec;
    CHECK((fs::is_directory(shaders, ec)));
    std::map<std::string, int> byExt;
    int total = 0;
    for (auto it = fs::recursive_directory_iterator(shaders, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;

        if (it->path().string().find("/fixtures/") != std::string::npos ||
            it->path().string().find("\\fixtures\\") != std::string::npos)
            continue;
        const std::string ext = it->path().extension().string();
        if (hasShaderExt(ext)) { ++byExt[ext]; ++total; }
    }
    for (const auto& kv : byExt)
        std::fprintf(stderr, "    %-6s %d\n", kv.first.c_str(), kv.second);
    std::fprintf(stderr, "    total runtime shaders: %d\n", total);
    CHECK((total > 0));
    CHECK((byExt[".slang"] > 0));
    return;
}

TEST_CASE("shader_contract_harness/ifdef_symbols") {

    const fs::path shaders = repoRoot() / "shaders";
    std::error_code ec;
    std::map<std::string, int> symbols;
    int directives = 0;
    for (auto it = fs::recursive_directory_iterator(shaders, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) continue;
        if (!hasShaderExt(it->path().extension().string())) continue;
        std::istringstream src(readFile(it->path()));
        std::string line;
        while (std::getline(src, line)) {
            const size_t h = line.find_first_not_of(" \t");
            if (h == std::string::npos || line[h] != '#') continue;
            std::string rest = line.substr(h + 1);
            const char* kw[] = {"ifdef", "ifndef"};
            for (const char* k : kw) {
                if (rest.rfind(k, 0) == 0) {
                    std::istringstream ls(rest.substr(std::string(k).size()));
                    std::string sym; ls >> sym;
                    if (!sym.empty()) { ++symbols[sym]; ++directives; }
                }
            }
        }
    }
    std::fprintf(stderr, "    #ifdef/#ifndef directives: %d across %zu distinct symbols\n",
                directives, symbols.size());
    for (const auto& kv : symbols)
        std::fprintf(stderr, "    %-28s %d\n", kv.first.c_str(), kv.second);
    CHECK((directives > 0));
    CHECK((symbols.size() > 1));
    for (const auto& kv : symbols) CHECK((kv.second > 0));
    return;
}

TEST_CASE("shader_contract_harness/missing_fixture" * doctest::should_fail()) {
    const fs::path bogus = repoRoot() / "shaders" / "__intentionally_absent__.frag";
    std::error_code ec;
    CHECK((fs::is_regular_file(bogus, ec)));
    return;
}

}

TEST_CASE("a stone's shadow and contact follow its own outline") {
    using namespace mc2::stones;
    // A flat bar 1.0 long and 0.4 wide, its lowest corner (under the origin) wider than what shows.
    std::vector<Vertex> verts{{{0.5f, 0.2f, 0.3f}, 0, {}, 0}, {{-0.5f, -0.2f, 0.3f}, 0, {}, 0}, {{0.0f, 0.9f, -0.2f}, 0, {}, 0}};
    const std::vector<Mesh> meshes(3, Mesh{0, 3, 0.3f, 0});
    std::vector<Mesh> near, far;
    feet(verts, meshes, near, far);
    REQUIRE(near.size() == 1); REQUIRE(far.size() == 1);
    CHECK(near[0].count == 72); CHECK(far[0].count == 24);
    CHECK(far[0].first + far[0].count == verts.size());
    CHECK(verts[near[0].first].v == 0.0f); CHECK(verts[near[0].first + 36].v == 1.0f); CHECK(verts[far[0].first].v == 1.0f);
    CHECK(verts[near[0].first + 1].p[0] == doctest::Approx(0.5f));       // along the bar
    CHECK(verts[near[0].first + 3 * 3 + 1].p[1] == doctest::Approx(0.2f));   // across it: the buried corner does not count
}
