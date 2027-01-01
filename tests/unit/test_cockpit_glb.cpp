// Cockpit interior kit reader (GameOS/gameos/cockpit_glb.h): a hand-built .glb parses into draws with glass last, node transforms
// are baked, the attach bone is read from extras, bad files are refused, and tonnage maps to the three kits. Offline, no engine.
#include "doctest.h"

#include "../../GameOS/gameos/cockpit_frame.h"

#include <cstring>
#include <string>
#include <vector>

namespace {
std::vector<uint8_t> makeGlb(const std::string& jsonIn, const std::vector<uint8_t>& bin) {
    std::string json = jsonIn;
    while (json.size() % 4) json += ' ';
    std::vector<uint8_t> b = bin;
    while (b.size() % 4) b.push_back(0);
    std::vector<uint8_t> out(12 + 8 + json.size() + 8 + b.size());
    auto put = [&](size_t at, uint32_t v) { std::memcpy(out.data() + at, &v, 4); };
    put(0, 0x46546C67u); put(4, 2u); put(8, static_cast<uint32_t>(out.size()));
    put(12, static_cast<uint32_t>(json.size())); put(16, 0x4E4F534Au);
    std::memcpy(out.data() + 20, json.data(), json.size());
    const size_t at = 20 + json.size();
    put(at, static_cast<uint32_t>(b.size())); put(at + 4, 0x004E4942u);
    std::memcpy(out.data() + at + 8, b.data(), b.size());
    return out;
}

// Two triangles sharing one 3-vertex buffer: positions only (36 bytes).
std::vector<uint8_t> triBin() {
    const float p[9] = {0, 0, 1, 1, 0, 1, 0, 1, 1};
    std::vector<uint8_t> b(sizeof(p));
    std::memcpy(b.data(), p, sizeof(p));
    return b;
}

const char* kJson = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,3]}],
"nodes":[{"name":"root","translation":[0,2,0],"children":[1,2]},{"mesh":0},{"mesh":1},
{"name":"cockpit_attach","extras":{"attach_bone":"j_COCKPIT"}}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":1}]},{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
"materials":[{"name":"M_Panel","pbrMetallicRoughness":{"roughnessFactor":0.4},"emissiveFactor":[1,0,0],"extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":3}}},
{"name":"M_Glass","alphaMode":"BLEND"}],
"buffers":[{"byteLength":36}],"bufferViews":[{"buffer":0,"byteLength":36}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,1],"max":[1,1,1]}]})";
}  // namespace

TEST_CASE("cockpit glb: draws put glass last, transforms bake, attach bone and emissive strength read") {
    const auto glb = makeGlb(kJson, triBin());
    const auto parsed = mc2::cockpit::parseGlb(glb, false);
    REQUIRE(parsed.has_value());
    const mc2::cockpit::Model& m = *parsed;
    CHECK(m.triangleCount() == 2);
    REQUIRE(m.draws.size() == 2);
    CHECK(m.firstGlassDraw == 1);
    CHECK(m.materials[m.draws[0].material].name == "M_Panel");
    CHECK(m.materials[m.draws[1].material].glass);
    CHECK(m.attachBone == "j_COCKPIT");
    CHECK(m.materials[0].emissive[0] == doctest::Approx(3.0f));
    CHECK(m.materials[0].roughness == doctest::Approx(0.4f));
    CHECK(m.vertices[0].pos[1] == doctest::Approx(2.0f));   // the root node's translation is baked in
    CHECK(m.boundsMax[1] == doctest::Approx(3.0f));
    // POSITION-only: the z=1 counter-clockwise triangle gets a +Z face normal (translation does not rotate it).
    for (const auto& v : m.vertices) { CHECK(v.nrm[0] == doctest::Approx(0.0f)); CHECK(v.nrm[1] == doctest::Approx(0.0f)); CHECK(v.nrm[2] == doctest::Approx(1.0f)); }
}

TEST_CASE("cockpit tail: world effects are drawn under the interior, the screen HUD over it, each in order") {
    struct Draw { int id; bool worldFx; };
    std::vector<Draw> draws{{1, false}, {2, true}, {3, false}, {4, true}};
    const auto screen = mc2::cockpit::takeScreenDraws(draws);
    REQUIRE((draws.size() == 2 && screen.size() == 2));
    CHECK((draws[0].id == 2 && draws[1].id == 4));
    CHECK((screen[0].id == 1 && screen[1].id == 3));
}

TEST_CASE("cockpit lookup follows a chassis override, changes of seat and remounts, including misses") {
    mc2::cockpit::InteriorCache cache;
    std::vector<std::string> requests;
    auto load = [&](const std::string& path) -> std::shared_ptr<const mc2::cockpit::Model> {
        requests.push_back(path);
        if (path != "data/cockpits/cockpit_interior_mw4_toy.glb") return {};
        return std::make_shared<mc2::cockpit::Model>();
    };
    CHECK_FALSE(cache.resolve("", nullptr, 1, load));
    CHECK_FALSE(cache.resolve("", "Stock", 1, load));
    CHECK_FALSE(cache.resolve("", "Stock", 1, load));
    CHECK(requests.size() == 1);
    CHECK(cache.resolve("data/objects/MW4_Toy.csv", "Stock", 1, load));
    CHECK(cache.resolve("data/objects/MW4_Toy.csv", nullptr, 1, load));
    CHECK(requests.size() == 2);
    CHECK_FALSE(cache.resolve("", "Stock", 1, load));
    CHECK_FALSE(cache.resolve("", "Stock", 2, load));
    CHECK(requests.size() == 4);
    CHECK(cache.resolve("", "mw4_toy", 2, load));
}

TEST_CASE("cockpit glb: transmission alone yields a translucent final draw") {
    std::string json = kJson;
    const std::string blend = R"("alphaMode":"BLEND")";
    json.replace(json.find(blend), blend.size(), R"("extensions":{"KHR_materials_transmission":{"transmissionFactor":0.75}})");
    const auto model = mc2::cockpit::parseGlb(makeGlb(json, triBin()), false);
    REQUIRE(model.has_value());
    CHECK(model->firstGlassDraw == 1);
    CHECK(model->materials[model->draws.back().material].baseColor[3] == doctest::Approx(0.25f));
}

TEST_CASE("cockpit glb: malformed files are refused with a reason") {
    const uint8_t junk[16] = {1, 2, 3};
    const auto junkParsed = mc2::cockpit::parseGlb(junk, false);
    REQUIRE_FALSE(junkParsed.has_value());
    CHECK_FALSE(junkParsed.error().empty());
    auto glb = makeGlb(kJson, triBin());
    glb.resize(glb.size() - 8);   // truncated binary chunk
    const auto truncated = mc2::cockpit::parseGlb(glb, false);
    REQUIRE_FALSE(truncated.has_value());
    CHECK_FALSE(truncated.error().empty());
    auto bad = makeGlb(std::string(kJson).replace(std::string(kJson).find("\"count\":3"), 9, "\"count\":9"), triBin());
    const auto badCount = mc2::cockpit::parseGlb(bad, false);
    REQUIRE_FALSE(badCount.has_value());
    CHECK_FALSE(badCount.error().empty());
}

TEST_CASE("cockpit glb: out-of-range glTF indices and byte ranges are refused, not read") {
    const auto refused = [](const std::string& from, const std::string& to) {
        std::string j = kJson;
        j.replace(j.find(from), from.size(), to);
        const auto r = mc2::cockpit::parseGlb(makeGlb(j, triBin()), false);
        REQUIRE_FALSE(r.has_value());
        CHECK_FALSE(r.error().empty());
    };
    refused("\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}]", "\"bufferViews\":[]");                    // missing bufferView
    refused("\"bufferView\":0,", "\"bufferView\":7,");                                                          // bufferView index past the array
    refused("\"bufferView\":0,", "\"bufferView\":-1,");
    refused("{\"buffer\":0,\"byteLength\":36}", "{\"buffer\":0,\"byteOffset\":40,\"byteLength\":36}");           // view offset past the chunk
    refused("{\"buffer\":0,\"byteLength\":36}", "{\"buffer\":0,\"byteOffset\":4294967295,\"byteLength\":36}");   // wrapping offset
    refused("{\"buffer\":0,\"byteLength\":36}", "{\"buffer\":0,\"byteLength\":4000}");                          // view longer than the chunk
    refused("\"bufferView\":0,\"componentType\"", "\"bufferView\":0,\"byteOffset\":30,\"componentType\"");       // accessor runs past its view
    refused("\"POSITION\":0},\"material\":1", "\"POSITION\":5},\"material\":1");                               // accessor index past the array
    refused("{\"mesh\":0}", "{\"mesh\":9}");                                                                    // mesh index past the array
    refused("\"count\":3", "\"count\":\"three\"");                                                              // wrong-typed field, no exception
}

TEST_CASE("cockpit glb: integers beyond 32 bits and bad texture sources are refused") {
    const auto refused = [](const std::string& from, const std::string& to) {
        std::string j = kJson;
        j.replace(j.find(from), from.size(), to);
        const auto r = mc2::cockpit::parseGlb(makeGlb(j, triBin()), false);
        REQUIRE_FALSE(r.has_value());
        CHECK_FALSE(r.error().empty());
    };
    refused("{\"buffer\":0,\"byteLength\":36}", "{\"buffer\":0,\"byteOffset\":4294967296,\"byteLength\":36}");   // 2^32 must not narrow to 0
    refused("\"bufferView\":0,", "\"bufferView\":4294967296,");                                                  // 2^32 must not narrow to view 0
    refused("\"POSITION\":0},\"material\":1", "\"POSITION\":4294967296},\"material\":1");                      // 2^32 must not narrow to accessor 0
    refused("\"count\":3", "\"count\":4294967299");                                                              // 2^32 + 3 must not narrow to 3
    refused("\"count\":3", "\"count\":-3");
    // A texture whose source is past the (empty) images array.
    refused("\"materials\":[{\"name\":\"M_Panel\",",
            "\"textures\":[{\"source\":999}],\"images\":[],\"materials\":[{\"name\":\"M_Panel\",\"normalTexture\":{\"index\":0},");
}

TEST_CASE("cockpit glb: index accessors decode as unsigned integers only") {
    const auto withIndices = [](int ctype, const std::vector<uint8_t>& bytes, int count) {
        std::vector<uint8_t> bin = triBin();
        bin.insert(bin.end(), bytes.begin(), bytes.end());
        const std::string j = std::string(R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":)") + std::to_string(bytes.size()) + R"(}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
{"bufferView":1,"componentType":)" + std::to_string(ctype) + R"(,"count":)" + std::to_string(count) + R"(,"type":"SCALAR"}]})";
        return mc2::cockpit::parseGlb(makeGlb(j, bin), false);
    };
    const uint8_t ok[3] = {0, 1, 2};
    CHECK(withIndices(5121, {ok, ok + 3}, 3).has_value());
    CHECK_FALSE(withIndices(5120, {ok, ok + 3}, 3).has_value());                          // signed byte
    const uint8_t neg[6] = {0xFF, 0xFF, 0, 0, 1, 0};
    CHECK_FALSE(withIndices(5122, {neg, neg + 6}, 3).has_value());                       // signed short
    const uint8_t big[12] = {0xFF, 0xFF, 0xFF, 0xFF, 1, 0, 0, 0, 2, 0, 0, 0};
    CHECK_FALSE(withIndices(5125, {big, big + 12}, 3).has_value());                      // UINT32_MAX is past the vertex count
}

TEST_CASE("cockpit glb: the index cap holds across mesh instances") {
    // Two instances of one 9M-entry byte index accessor: each is under the 12M cap alone, together they are not.
    std::vector<uint8_t> bin = triBin();
    bin.resize(36 + 9000000, 0);
    const char* j = R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0,1]}],"nodes":[{"mesh":0},{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":9000000}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
{"bufferView":1,"componentType":5121,"count":9000000,"type":"SCALAR"}]})";
    const auto r = mc2::cockpit::parseGlb(makeGlb(j, bin), false);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error() == "model too large");
    std::string one = j;
    one.replace(one.find("\"nodes\":[0,1]"), 13, "\"nodes\":[0]");
    CHECK(mc2::cockpit::parseGlb(makeGlb(one, bin), false).has_value());
}

TEST_CASE("cockpit glb: node cycles, duplicate edges and oversized enum fields are refused") {
    const auto refused = [](const std::string& from, const std::string& to) {
        std::string j = kJson;
        j.replace(j.find(from), from.size(), to);
        const auto r = mc2::cockpit::parseGlb(makeGlb(j, triBin()), false);
        REQUIRE_FALSE(r.has_value());
        CHECK_FALSE(r.error().empty());
    };
    refused("{\"mesh\":0}", "{\"mesh\":0,\"children\":[1]}");                     // node 1 is its own child
    refused("\"children\":[1,2]", "\"children\":[0]");                              // root is its own child
    refused("\"children\":[1,2]", "\"children\":[1,1,1,1,1,1,1,1]");               // one node referenced many times
    refused("\"scene\":0", "\"scene\":4294967296");                                 // 2^32 must not narrow to scene 0
    refused("\"POSITION\":0},\"material\":1", "\"POSITION\":0,\"x\":0},\"mode\":4294967300,\"material\":1");   // 2^32+4 must not become triangles
    refused("\"material\":1}]}", "\"material\":4294967297}]}");                     // 2^32+1 must not select material 1
    // A self-referencing node with thousands of child entries is refused up front, not after allocating them.
    std::string many = "[";
    for (int i = 0; i < 20000; ++i) many += i ? ",1" : "1";
    refused("{\"mesh\":0}", "{\"mesh\":0,\"children\":" + many + "]}");
}

TEST_CASE("cockpit glb: missing normals follow the triangle winding") {
    // Clockwise winding (indices 0,2,1) of the z=1 triangle faces -Z.
    std::vector<uint8_t> bin = triBin();
    const uint8_t idx[3] = {0, 2, 1};
    bin.insert(bin.end(), idx, idx + 3);
    const char* j = R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":3}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},{"bufferView":1,"componentType":5121,"count":3,"type":"SCALAR"}]})";
    const auto r = mc2::cockpit::parseGlb(makeGlb(j, bin), false);
    REQUIRE(r.has_value());
    for (const auto& v : r->vertices) CHECK(v.nrm[2] == doctest::Approx(-1.0f));
}

TEST_CASE("cockpit glb: node transforms use the glTF column convention, as TRS and as a matrix") {
    // Scale (2,3,4), then 90 degrees about +Z (x -> y, y -> -x), then translate (10,20,30); the child adds (1,0,0) in its parent's space.
    // The engine's row convention (the transposed rotation, or the translation in row 3) puts the vertices elsewhere.
    const auto positions = [](const std::string& root) {
        const std::string j = R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{)" + root + R"(,"mesh":0,"children":[1]},
{"mesh":0,"translation":[1,0,0]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
"bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}]})";
        const auto r = mc2::cockpit::parseGlb(makeGlb(j, triBin()), false);
        REQUIRE(r.has_value());
        std::vector<float> out;
        for (const auto& v : r->vertices) out.insert(out.end(), v.pos, v.pos + 3);
        return out;
    };
    const std::vector<float> want = {10, 20, 34, 10, 22, 34, 7, 20, 34,     // the root's (0,0,1) (1,0,1) (0,1,1)
                                     10, 22, 34, 10, 24, 34, 7, 22, 34};    // the child's, one unit along the root's x
    for (const char* root : {R"("translation":[10,20,30],"rotation":[0,0,0.70710678118654752,0.70710678118654752],"scale":[2,3,4])",
                             R"("matrix":[0,2,0,0,-3,0,0,0,0,0,4,0,10,20,30,1])"}) {
        const std::vector<float> got = positions(root);
        REQUIRE(got.size() == want.size());
        for (size_t i = 0; i < want.size(); ++i) { CAPTURE(root); CAPTURE(i); CHECK(got[i] == doctest::Approx(want[i])); }
    }
}

TEST_CASE("cockpit glb: tonnage picks the kit") {
    CHECK(mc2::cockpit::variantForTonnage(20.0f) == 0);
    CHECK(mc2::cockpit::variantForTonnage(35.0f) == 0);
    CHECK(mc2::cockpit::variantForTonnage(50.0f) == 1);
    CHECK(mc2::cockpit::variantForTonnage(55.0f) == 1);
    CHECK(mc2::cockpit::variantForTonnage(70.0f) == 2);
    CHECK(mc2::cockpit::variantForTonnage(100.0f) == 2);
    CHECK(std::string(mc2::cockpit::variantName(2)) == "assault");
}
