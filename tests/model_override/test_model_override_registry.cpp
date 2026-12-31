// Minimal assert-based runner. Returns nonzero on any failure.
// Fixtures dir comes from argv[1]; the compiled binary lives in the build tree.
#include "model_override_registry.h"
#include "RenderCore/TreeCanopy.h"
#include "Gates/render_options.h"
#include <chrono>
#include <cstdio>
#include <string>
#include "loose_asset_priority.h"
#include <nlohmann/json.hpp>

static int failures = 0;
#define CHECK(c) do{ if(!(c)){ printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } }while(0)

// Optional second argument supplies only the eight rights-controlled
// *.leaves files and pictures.bin. Model and texture bytes are stand-ins,
// so this exercises dependency checks without distributing the artwork.
static void checkCanopy(const std::filesystem::path& fixtures, const char* golden) {
    namespace fs = std::filesystem;
    using namespace mc2::canopy;
    const auto root = fs::temp_directory_path() /
        ("mc2-canopy-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) { CHECK(false); return; }
    const auto dir = root/"data/model_overrides", textures = root/"data/tgl/1024";
    fs::create_directories(dir);
    fs::create_directories(textures);
    fs::copy_file(fixtures/"models.json",dir/"models.json");
    ModelOverrideRegistry registry;
    CHECK(registry.loadFromFile((dir/"models.json").string(),dir.generic_string())==4);
    const auto* first = registry.resolve("tree","tc1_1");
    CHECK(first);
    if (first) CHECK(!registry.readCanopy(*first,"mc2_01")); // older provider
    fs::copy_file(fixtures/"canopy.json",dir/"canopy.json");
    std::ofstream(textures/"fixture.tga") << "fixture.tga";
    if (golden) fs::copy_file(fs::path(golden)/"pictures.bin",dir/"pictures.bin");
    for (unsigned k=0; k<pinnedSpecies; ++k) {
        const auto* rec = registry.resolve("tree",species[k].appearance.data());
        CHECK(rec);
        if (!rec) continue;
        fs::create_directories(dir/species[k].family);
        for (unsigned i=0; i<4; ++i) {
            auto& path = i ? rec->lods.at(i-1).sourceRelPath : rec->sourceRelPath;
            std::ofstream(dir/path) << path;
        }
        CHECK(!registry.readCanopy(*rec,"mc2_01")); // missing cook
        if (!golden) continue;
        for (unsigned l=0; l<2; ++l) {
            const auto file = rec->appearanceName+"."+std::to_string(l)+".leaves";
            fs::copy_file(fs::path(golden)/file,dir/file);
        }
        CHECK(!registry.readCanopy(*rec,"mc2_02"));
        auto chain = registry.readCanopy(*rec,"mc2_01");
        CHECK(chain && chain->kind==k);
        if (!chain) continue;
        for (unsigned l=0; l<2; ++l) {
            const auto& words = chain->words[l];
            std::vector<Leaf> leaves(species[k].fits[l].count);
            std::memcpy(leaves.data(),words.data(),leaves.size()*sizeof(Leaf));
            auto bytes = cook(k,l,leaves,std::span(words).last(leaves.size()));
            CHECK(bytes.size()==words.size()*4);
            CHECK(!bytes.empty() && !std::memcmp(bytes.data(),words.data(),bytes.size()));
            std::vector<uint32_t> decoded;
            CHECK(!decode(bytes,(k+1)%4,l,decoded));
            if (!bytes.empty()) bytes.pop_back();
            CHECK(!decode(bytes,k,l,decoded));
        }
        std::ofstream(dir/rec->sourceRelPath) << "changed";
        CHECK(!registry.readCanopy(*rec,"mc2_01"));
        std::ofstream(dir/rec->sourceRelPath) << rec->sourceRelPath;
    }
    if (first) {
        // Exercise variable counts without needing any artwork or the lab atlas.
        std::vector<uint8_t> atlas(scanBytes);
        auto write = [&](const auto& path, const auto& data) {
            std::ofstream(dir/path,std::ios::binary).write(reinterpret_cast<const char*>(data.data()),data.size());
            return mc2::content::fastHash(data);
        };
        auto doc = nlohmann::json::parse(std::ifstream(dir/"canopy.json"));
        doc["version"] = 2;
        doc["pictures"] = write("pictures.bin",atlas);
        auto& fits = doc["chains"]["tc1_1"]["fits"];
        Leaf leaf{};
        leaf.tag = (100u<<24)|8;
        leaf.axes[1] = leaf.axes[3] = 0x3c000000;
        std::vector<uint8_t> data(44);
        std::memcpy(data.data(),&leaf,sizeof leaf);
        for (int i=0;i<2;++i)
            fits.push_back({{"digest",write("tc1_1."+std::to_string(i)+".leaves",data)},
                            {"count",1},{"height",55},{"length",2.5}});
        auto load = [&] {
            std::ofstream(dir/"canopy.json") << doc;
            return registry.readCanopy(*first,"mc2_01");
        };
        auto chain = load();
        CHECK(chain && chain->fits[0].length==2.5f && chain->words[1].size()==11);
        doc["version"] = 1;
        CHECK(!load());
        doc["version"] = 2;
        fits[0]["count"] = 4294967297ull;
        CHECK(!load());
        fits[0]["count"] = 1;
        fits[1]["length"] = -1;
        CHECK(!load());
        fits[1]["length"] = 1;
        atlas.back() = 1;
        write("pictures.bin",atlas);
        CHECK(!load());
    }
    fs::remove(textures/"fixture.tga");
    if (first) CHECK(!registry.readCanopy(*first,"mc2_01"));
    fs::remove_all(root);
}

int main(int argc, char** argv) {
    const std::string dir = (argc > 1) ? argv[1] : "fixtures";
    checkCanopy(std::filesystem::path(dir)/"canopy",argc>2 ? argv[2] : nullptr);
    for (auto name : {"pine1dead", "pine2dead", "pine3dead"}) {
        CHECK(ModelOverrideRegistry::keepStockTree(name, "open_pine"));
        CHECK(!ModelOverrideRegistry::keepStockTree(name, "snag"));
    }
    for (auto name : {"oak1dead", "oak2dead", "oak3dead", "maple1dead", "maple2dead", "maple3dead", "birch3dead"}) {
        CHECK(ModelOverrideRegistry::keepStockTree(name, "broadleaf"));
        CHECK(!ModelOverrideRegistry::keepStockTree(name, "snag"));
    }
    CHECK(!ModelOverrideRegistry::keepStockTree("pine3", "open_pine"));
    CHECK(!ModelOverrideRegistry::keepStockTree("maple1", "broadleaf"));
    CHECK(!ModelOverrideRegistry::keepStockTree("moddead", "broadleaf"));
    CHECK(!ModelOverrideRegistry::keepsStockModel("pine1dead", "open_pine", false));
    CHECK(!ModelOverrideRegistry::keepsStockModel("oak2dead", "broadleaf", false));
    CHECK(ModelOverrideRegistry::keepsStockModel("pine1dead", "open_pine", true));
    {
        ModelOverrideRegistry registry;
        CHECK(registry.resolveSnags("oak2dead").empty());
        auto path = std::filesystem::temp_directory_path() /
            ("mc2-snags-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
        nlohmann::json doc;
        auto add = [&](std::string key) {
            nlohmann::json e{{"replaces", key}, {"type", "model"}, {"renderOnly", true},
                             {"fallback", "stock"}, {"source", "near.glb"}, {"upAxis", "y"}};
            e["materials"]["version"]=2;
            e["materials"]["slots"].push_back({{"slot",0},{"reviewed",true},{"class","wood"},{"alphaMode","OPAQUE"}});
            for (int i=1; i<=3; ++i)
                e["lods"].push_back({{"lod",i},{"distance",400*i},{"source","far.glb"}});
            doc["overrides"].push_back(e);
        };
        auto load = [&](const char* dir) {
            std::ofstream(path) << doc;
            registry.mergeFromFile(path.string(), dir);
            doc.clear();
        };
        for (auto name : {"island","small","jacaranda","leaning","poplar","poplar_b","pine","fir","young_pine","young_fir"})
            add(std::string("snag:")+name);
        for (auto name : {"snag:palm_a", "snag:palm_b"}) {
            add(name);
            doc["overrides"].back()["materials"]["slots"].push_back({{"slot",1},{"reviewed",true},{"class","wood"},{"alphaMode","MASK"}});
        }
        load("mods/woods");
        for (auto name : {"palm", "Palms", "alienpalmtree2"}) CHECK(registry.resolveSnags(name).size()==2);
        for (auto name : {"Oak2Dead","maple1dead","Willow3Dead","birch2dead","birchclump1dead"})
            CHECK(registry.resolveSnags(name).size()==3);
        CHECK(registry.resolveSnags("pine1dead").size()==4);
        CHECK(registry.resolveSnags("pine1").empty());
        CHECK(registry.resolveSnags("moddead").empty());
        CHECK(!registry.resolveBuilding("pine"));
        add("snag:poplar");
        doc["overrides"].back()["lods"][2]["lod"]=4;
        load("mods/woods");
        CHECK(registry.resolveSnags("birch3dead").empty());
        add("snag:island");
        add("tree:pine1dead");
        load("mods/other");
        CHECK(registry.resolveSnags("oak2dead").empty());
        CHECK(registry.resolveSnags("pine1dead").empty());
        std::filesystem::remove(path);
    }
    auto fx = [&](const char* f){ return dir + "/" + f; };

    {
        ModelOverrideRegistry r;
        CHECK(r.loadFromFile(fx("vehicle.json"), "mods/vehicles") == 1);
        const auto* vehicle = r.resolve("vehicle", "lrmc");
        CHECK(vehicle && vehicle->lods.size() == 2);
        CHECK(!r.resolve("staticProp", "lrmc"));
        if (vehicle && vehicle->lods.size() == 2) {
            CHECK(vehicle->lods[1].distance == 700);
            CHECK(vehicle->manifestDir == "mods/vehicles");
        }
    }

    {   // An unstamped user KTX2 wins even when a stock TGA has the same stem.
        const auto fixture = std::filesystem::temp_directory_path() / "mc2-sidecar-priority-fixture";
        std::filesystem::create_directories(fixture);
        const auto sidecar = fixture / "building.ktx2";
        const auto source = fixture / "building.tga";
        const auto stamp = sidecar.string() + ".cookstamp";
        { std::ofstream out(source); out << "stock"; }
        { std::ofstream out(sidecar); out << "hello"; }
        CHECK(!verifiedLooseStockAsset(sidecar));
        CHECK(looseAssetDiffers(sidecar.string(), {}));
        // FNV-1a-64 standard vector in a deploy-only stock receipt.
        { std::ofstream out(stamp); out << "mc2-stock-v1 a430d84680aabd0b\n"; }
        CHECK(verifiedLooseStockAsset(sidecar));
        CHECK(!verifiedLooseStockAsset(source));
        { std::ofstream out(sidecar); out << "jello"; } // same-size user edit
        CHECK(!verifiedLooseStockAsset(sidecar));
        CHECK(looseAssetDiffers(sidecar.string(), {}));
        std::filesystem::remove(source); // archived-only sources do not change the verdict
        CHECK(!verifiedLooseStockAsset(sidecar));
        { std::ofstream out(stamp); out << "invalid"; }
        CHECK(!verifiedLooseStockAsset(sidecar));
        std::filesystem::remove(sidecar);
        CHECK(!verifiedLooseStockAsset(sidecar));
        std::filesystem::remove(stamp);
        std::filesystem::remove(fixture);
    }

    {   // A legacy overlay of a kit building must win; extracted stock must not.
        const auto fixture = std::filesystem::temp_directory_path() / "mc2-building-priority-fixture";
        std::filesystem::create_directories(fixture / "mods/test/data/tgl");
        const std::vector<unsigned char> stock{'s', 't', 'o', 'c', 'k'};
        for (const char* name : {"chemicalplant.ini", "chemicalplant.tgl", "chemicalplant.ase",
                                 "chemicalplant.glb", "chemicalplantd.tgl", "chemicalplant.agl", "cp.tga", "cp.ktx2"}) {
            const auto path = fixture / "mods/test/data/tgl" / name;
            { std::ofstream out(path, std::ios::binary); out << "stock"; }
            CHECK(!looseAssetDiffers(path.string().c_str(), stock));
            { std::ofstream out(path, std::ios::binary); out << "modded building"; }
            CHECK(looseAssetDiffers(path.string().c_str(), stock));
            CHECK(looseAssetDiffers(path.string().c_str(), {}));
            std::filesystem::remove(path);
            CHECK(!looseAssetDiffers(path.string().c_str(), stock));
        }
        // Root manifests merge after the kit, with provider-relative sources retained.
        ModelOverrideRegistry r;
        CHECK(r.loadFromFile(fx("valid.json"), "mods/mc2-industrial-kit/data/model_overrides") == 1);
        CHECK(r.mergeFromFile(fx("valid.json"), "data/model_overrides") == 1);
        CHECK(r.resolve("staticProp", "example_name")->manifestDir == "data/model_overrides");
        CHECK(r.mergeFromFile(fx("valid.json"), "mods/test/data/model_overrides") == 1);
        CHECK(r.resolve("staticProp", "example_name")->manifestDir == "mods/test/data/model_overrides");
    }

    {   ModelOverrideRegistry r;
        int n = r.loadFromFile(fx("valid.json"), dir);
        CHECK(n == 1);
        CHECK(r.count() == 1);
        const ModelOverrideRecord* m = r.resolve("staticProp", "example_name");
        CHECK(m != nullptr);
        if (m) {
            CHECK(m->overrideClass == "staticprop");
            CHECK(m->appearanceName == "example_name");
            CHECK(m->scale == 1.0f);
            CHECK(!m->lateCoverageFringe);
            CHECK(m->sourceRelPath == "source/props/example.glb");
        }
        CHECK(r.resolve("STATICPROP", "Example_Name") != nullptr);
        CHECK(r.resolve("tree", "example_name") == nullptr);
        CHECK(r.resolve(nullptr, "example_name") == nullptr);
        CHECK(r.resolve("staticProp", nullptr) == nullptr);
    }
    {   ModelOverrideRegistry r; CHECK(r.loadFromFile(fx("not_renderonly.json"), dir) == 0); }
    {   ModelOverrideRegistry r; CHECK(r.loadFromFile(fx("bad_fallback.json"), dir) == 0); }
    {   ModelOverrideRegistry r; CHECK(r.loadFromFile(fx("bad_scale.json"), dir) == 0); }
    {   ModelOverrideRegistry r; CHECK(r.loadFromFile(fx("unsafe_paths.json"), dir) == 0); }
    {   ModelOverrideRegistry r;
        CHECK(r.loadFromFile(fx("dup.json"), dir) == 1);
        const ModelOverrideRecord* m = r.resolve("staticProp", "dup_name");
        CHECK(m != nullptr);
        if (m) CHECK(m->sourceRelPath == "first.glb");
    }
    {   ModelOverrideRegistry r;
        CHECK(r.loadFromFile(fx("non_object_entry.json"), dir) == 1);
        CHECK(r.resolve("tree", "ok") != nullptr);
        CHECK(r.resolveBuilding("OK") == r.resolve("tree", "ok"));   // a building that reuses a tree shape name
        CHECK(r.resolveBuilding("missing") == nullptr);
    }
    {   ModelOverrideRegistry r;
        CHECK(r.loadFromFile(fx("valid.json"), dir) == 1);
        CHECK(r.resolveBuilding("example_name") == r.resolve("staticProp", "example_name"));   // a staticProp record wins
    }
    {   ModelOverrideRegistry r; CHECK(r.loadFromFile(fx("malformed.json"), dir) == 0); }
    {   ModelOverrideRegistry r; CHECK(r.loadFromFile(fx("does_not_exist.json"), dir) == 0); }
    {   ModelOverrideRegistry r; CHECK(r.loadFromFile(fx("type_mismatch.json"), dir) == 0); }
    {   ModelOverrideRegistry r;
        CHECK(r.loadFromFile(fx("pbr.json"), dir) == 13);
        const auto* good = r.resolve("staticProp", "valid");
        CHECK(good && good->materials.size() == 1);
        CHECK(good && good->lateCoverageFringe);
        if (good && !good->materials.empty()) {
            CHECK(good->materials[0].materialClass == 4);
            CHECK(good->materials[0].uvScale[1] == 3);
        }
        for (const char* name : {"unreviewed", "bad_class", "unsafe", "bad_uv", "bad_scalar", "dielectric_metal", "bad_version", "duplicate", "huge_slot", "huge_version", "rust_metal"}) {
            const auto* bad = r.resolve("staticProp", name);
            CHECK(bad != nullptr); // bad detail keeps the geometry override
            if (bad) CHECK(bad->materials.empty());
        }
        const auto* two = r.resolve("staticProp", "two_slots");
        CHECK(two && two->materials.size() == 2);
        ModelOverrideRegistry empty;
        CHECK(empty.loadFromFile(fx("valid.json"), dir) == 1);
        const auto* unmapped = empty.resolve("staticProp", "example_name");
        CHECK(unmapped && unmapped->materials.empty());
        CHECK(r.mergeFromFile(fx("pbr.json"), "another-provider") == 13);
        const auto* replaced = r.resolve("staticProp", "valid");
        CHECK(replaced && replaced->manifestDir == "another-provider");
    }
    {   // materials v2, destroyed chains, condition variants (content pipeline packages).
        ModelOverrideRegistry r;
        CHECK(r.loadFromFile(fx("content_v2.json"), dir) == 5);
        const auto* h = r.resolve("staticProp", "hangar");
        CHECK(h != nullptr);
        if (h) {
            CHECK(h->destroyed.sourceRelPath == "hangar/pristine_destroyed_lod0.glb");
            CHECK(h->conditions.size() == 2);                       // "ruined" dropped
            const auto* worn = h->condition("worn");
            CHECK(worn && worn->intact.sourceRelPath == "hangar/worn_intact_lod0.glb");
            CHECK(worn && worn->destroyed.sourceRelPath == "hangar/worn_destroyed_lod0.glb");
            const auto* abandoned = h->condition("abandoned");
            CHECK(abandoned && !abandoned->destroyed.present());    // falls back to the pristine destroyed chain
            CHECK(h->condition("") == nullptr);
            CHECK(h->materials.size() == 3);
            if (h->materials.size() == 3) {
                CHECK(h->materials[0].materialClass == 2 && h->materials[0].alphaMode == 0);
                CHECK(h->materials[0].normalPath == "hangar/detail/0_normal.ktx2");
                CHECK(h->materials[1].materialClass == 3 && h->materials[1].metallic == 1.0f);   // class default
                CHECK(h->materials[1].roughness == 0.45f && h->materials[1].ormPath.empty());
                CHECK(h->materials[2].alphaMode == 2 && h->materials[2].alphaCutoff == 0.4f);
                CHECK(h->materials[2].metallic == 0.7f);
            }
        }
        for (const char* name : {"concrete_metal", "ktx_in_v1", "blend"}) {
            const auto* m = r.resolve("staticProp", name);
            CHECK(m && m->materials.empty());          // never metal from a non-metal class; v1 stays TGA-only
        }
        const auto* bd = r.resolve("staticProp", "bad_destroyed");
        CHECK(bd && !bd->destroyed.present());

        CHECK(r.mergeConditionsFromFile(fx("conditions.json")) == 3);   // "derelict" dropped
        CHECK(r.selectedCondition("mc2_01", "hangar") == "abandoned");
        CHECK(r.selectedCondition("data/missions/MC2_01.fit", "Quonset") == "worn");   // wildcard, path + case
        CHECK(r.selectedCondition("mc2_10", "hangar").empty());                       // explicit pristine
        CHECK(r.selectedCondition("mc2_24", "hangar").empty());                       // default pristine
    }
    {   // VFS mount order: lowest priority first; active last; env deps highest-first; de-duplicated.
        const auto order = modelOverrideMountOrder("camp", "addon_a, addon_b;base", {"base"});
        CHECK(order.size() == 4);
        if (order.size() == 4) {
            CHECK(order[0] == "mods/addon_b");
            CHECK(order[1] == "mods/addon_a");
            CHECK(order[2] == "mods/base");
            CHECK(order[3] == "mods/camp");
        }
        const auto stockAddons = modelOverrideMountOrder("", "content_pack", {});
        CHECK(stockAddons.size() == 1 && stockAddons[0] == "mods/content_pack");
        CHECK(modelOverrideMountOrder("", "", {}).empty());
    }
    {   // Two mounted mods both ship data/model_overrides/models.json: each provider's own file merges
        // (the VFS would resolve only the winner), every key survives, the higher-priority mod wins a
        // duplicate, and a kit declared as a dependency merges below the active mod.
        namespace fs = std::filesystem;
        const fs::path root = fs::temp_directory_path() / "mc2-two-mod-models-fixture";
        auto write = [&](const char* mod, const char* body) {
            const fs::path d = root / "mods" / mod / "data/model_overrides";
            fs::create_directories(d);
            std::ofstream(d / "models.json") << body;
        };
        write("mc2-vehicle-kit", R"({"overrides":[
            {"type":"model","class":"vehicle","replaces":"vehicle:lrmc","source":"lrmc/lod0.glb","fallback":"stock","renderOnly":true,"scale":1.0},
            {"type":"model","class":"vehicle","replaces":"vehicle:harasser","source":"harasser/lod0.glb","fallback":"stock","renderOnly":true,"scale":1.0},
            {"type":"model","replaces":"staticprop:quonset","source":"kit_quonset.glb","fallback":"stock","renderOnly":true,"scale":1.0}]})");
        write("bt2018-props", R"({"overrides":[
            {"type":"model","replaces":"staticprop:quonset","source":"bt_quonset/lod0.glb","fallback":"stock","renderOnly":true,"scale":1.0},
            {"type":"model","replaces":"staticprop:lookouttower","source":"bt_tower/lod0.glb","fallback":"stock","renderOnly":true,"scale":1.0}]})");
        const auto dirs = modelOverrideProviderDirs(modelOverrideMountOrder("bt2018-props", "mc2-vehicle-kit", {}));
        CHECK(dirs.size() == 3);
        if (dirs.size() == 3) {
            CHECK(dirs[0] == "data/model_overrides");
            CHECK(dirs[1] == "mods/mc2-vehicle-kit/data/model_overrides");
            CHECK(dirs[2] == "mods/bt2018-props/data/model_overrides");
        }
        {   // the new trees: above the install's own record, below a mod's, and the covered record comes back while they are off
            const fs::path saved = fs::current_path();
            write("remastered-trees", R"({"overrides":[
                {"type":"model","replaces":"tree:tc1_1","source":"new.glb","fallback":"stock","renderOnly":true,"scale":1.0},
                {"type":"model","replaces":"tree:tc1_2","source":"new.glb","fallback":"stock","renderOnly":true,"scale":1.0}]})");
            write("own", R"({"overrides":[{"type":"model","replaces":"tree:tc1_2","source":"own.glb","fallback":"stock","renderOnly":true,"scale":1.0}]})");
            fs::create_directories(root / "data/model_overrides");
            std::ofstream(root / "data/model_overrides/models.json") << R"({"overrides":[{"type":"model","replaces":"tree:tc1_1","source":"old.glb","fallback":"stock","renderOnly":true,"scale":1.0}]})";
            fs::current_path(root);
            ModelOverrideRegistry t;
            for (const auto& d : modelOverrideProviderDirs(modelOverrideMountOrder("own", "", {}))) t.mergeFromFile(d + "/models.json", d);
            fs::current_path(saved);
            std::ofstream(root / "data/model_overrides/old.glb") << "x";
            t.probeTreeModels(root);
            fs::remove_all(root / "data"); fs::remove_all(root / "mods/remastered-trees");
            mc2::options::g_current.updatedTrees = true;   // the high-detail trees' own switch: without it the install's models never draw
            const auto* covered = t.resolve("tree", "tc1_1");
            CHECK((covered && covered->fromTreePack() && t.withoutTreePack(*covered) && t.withoutTreePack(*covered)->sourceRelPath == "old.glb"));
            CHECK((t.resolve("tree", "tc1_2") && t.resolve("tree", "tc1_2")->sourceRelPath == "own.glb"));
            mc2::options::g_current = {};
        }
        ModelOverrideRegistry r;
        for (const auto& d : dirs) r.mergeFromFile((root / d / "models.json").string(), d);
        CHECK(r.count() == 4);
        const auto* lrmc = r.resolve("vehicle", "lrmc");
        CHECK(lrmc && lrmc->manifestDir == "mods/mc2-vehicle-kit/data/model_overrides");
        CHECK(r.resolve("vehicle", "harasser"));
        CHECK(r.resolve("staticProp", "lookouttower"));
        const auto* q = r.resolve("staticProp", "quonset");
        CHECK(q && q->manifestDir == "mods/bt2018-props/data/model_overrides" && q->sourceRelPath == "bt_quonset/lod0.glb");
        fs::remove_all(root);
    }
    {   // A release install ships the tree manifest without the tree GLBs: no tree model counts as installed.
        namespace fs = std::filesystem;
        const auto root = fs::temp_directory_path() / "mc2-tree-probe-fixture";
        fs::remove_all(root);
        fs::create_directories(root / "data/model_overrides/island_tree_02");
        const auto manifest = root / "data/model_overrides/models.json";
        { std::ofstream out(manifest); out << R"({"overrides":[{"type":"model","replaces":"tree:tc1_1","renderOnly":true,"fallback":"stock","scale":1.0,"source":"island_tree_02/lod0.glb"}]})"; }
        ModelOverrideRegistry r;
        CHECK(r.mergeFromFile(manifest.generic_string(), "data/model_overrides") == 1);
        r.probeTreeModels(root);
        CHECK(!r.hasTreeModels());
        { std::ofstream out(root / "data/model_overrides/island_tree_02/lod0.glb"); out << "glb"; }
        r.probeTreeModels(root);
        CHECK(r.hasTreeModels());
        fs::remove_all(root);
    }
    {   // Mod model gaps: per-LOD materials (far card), Y-up models read as authored, textures beside the model.
        namespace fs = std::filesystem;
        const auto root = fs::temp_directory_path() / "mc2-mod-gaps-fixture";
        fs::remove_all(root);
        fs::create_directories(root);
        auto writeGlb = [&](const char* name, const std::string& json) {
            std::string padded = json;
            while (padded.size() % 4) padded += ' ';
            std::ofstream out(root / name, std::ios::binary);
            auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
            out.write("glTF", 4); u32(2); u32(static_cast<uint32_t>(20 + padded.size()));
            u32(static_cast<uint32_t>(padded.size())); out.write("JSON", 4); out << padded;
            return (root / name).generic_string();
        };
        const auto maker = writeGlb("maker.glb", R"({"asset":{"version":"2.0"},"nodes":[{"name":"TreeMakerUnits","scale":[5.01,5.01,5.01]}]})");
        const auto plain = writeGlb("plain.glb", R"({"asset":{"version":"2.0"},"nodes":[{"name":"Tower"}]})");
        CHECK(glbIsTreeMakerOutput(maker));
        CHECK(!glbIsTreeMakerOutput(plain));
        CHECK(!glbIsTreeMakerOutput((root / "missing.glb").generic_string()));
        { std::ofstream out(root / "junk.glb"); out << "not a glb"; }
        CHECK(!glbIsTreeMakerOutput((root / "junk.glb").generic_string()));

        const auto manifest = root / "models.json";
        {   std::ofstream out(manifest);
            out << R"({"overrides":[
              {"type":"model","class":"tree","replaces":"tree:oak","source":"oak/l0.glb","renderOnly":true,"scale":1.0,"fallback":"stock","upAxis":"y",
               "materials":{"version":2,"slots":[{"slot":0,"reviewed":true,"class":"wood","albedo":"oak/l0_bark.ktx2"}]},
               "lods":[{"lod":1,"source":"oak/l1.glb","distance":288.0},
                       {"lod":3,"source":"oak/l3.glb","distance":600.0,
                        "materials":{"version":2,"slots":[{"slot":0,"reviewed":true,"class":"dielectric","alphaMode":"MASK","albedo":"oak/l3_card.ktx2"}]}}]},
              {"type":"model","class":"tree","replaces":"tree:pine","source":"pine/l0.glb","renderOnly":true,"scale":1.0,"fallback":"stock","upAxis":"up"}]})"; }
        ModelOverrideRegistry r;
        CHECK(r.mergeFromFile(manifest.generic_string(), "mods/m/data/model_overrides") == 2);
        const auto* oak = r.resolve("tree", "oak");
        CHECK(oak && oak->upAxisY);
        if (oak && oak->lods.size() == 2) {
            CHECK(!oak->lods[0].material);   // no own materials: the record's apply, as before
            CHECK(oak->lods[1].material && oak->lods[1].material->materials.size() == 1);
            if (oak->lods[1].material) {
                CHECK(oak->lods[1].material->materials[0].albedoPath == "oak/l3_card.ktx2");
                CHECK(oak->lods[1].material->manifestDir == "mods/m/data/model_overrides");
                CHECK(oak->materials[0].albedoPath == "oak/l0_bark.ktx2");   // the card's slot never replaces LOD0's
            }
        } else CHECK(false);
        const auto* pine = r.resolve("tree", "pine");
        CHECK(pine && !pine->upAxisY);   // a bad upAxis is logged and the record stays on the legacy axis

        ModelOverrideRecord rec;
        rec.manifestDir = "mods/m/data/model_overrides";
        CHECK(modelOverrideReadsYUp(rec, maker));      // tree-maker output from a mod: read as is
        CHECK(!modelOverrideReadsYUp(rec, plain));     // any other mod model keeps the legacy axis
        rec.manifestDir = "data/model_overrides";
        CHECK(!modelOverrideReadsYUp(rec, maker));     // the install's own records never change
        rec.upAxisY = true;
        CHECK(modelOverrideReadsYUp(rec, plain));

        ModelOverrideRecord box;
        box.manifestDir = "mods/m/data/model_overrides";
        const auto dirs = modelOverrideTextureDirs(box, "oak/l0.glb");
        CHECK(dirs.size() == 2 && dirs[0] == "mods/m/data/model_overrides/oak" && dirs[1] == "mods/m/data/model_overrides");
        CHECK(modelOverrideTextureDirs(box, "flat.glb").size() == 1);
        box.canopyOnly = true;
        CHECK(modelOverrideTextureDirs(box, "oak/l0.glb") == std::vector<std::string>{"mods/m/data/tgl/1024"});
        fs::remove_all(root);
    }
    printf(failures ? "TESTS FAILED (%d)\n" : "ALL TESTS PASSED\n", failures);
    return failures ? 1 : 0;
}
