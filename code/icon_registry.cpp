#include "mc2_czstring.h"
#include "icon_registry.h"
#include "icon_decode_cache.h"
#include "pilot_portrait_manifest.h"
#include "asystem.h"
#include "file.h"
#include "inifile.h"
#include "fastfile.h"
#include "asset_scale.h"
#include "../mclib/texture_assets.h"
#include "../RenderCore/KtxLoader.h"
#include "../GameOS/gameos/texture_decode.h"
#include "../GameOS/gameos/gos_render.h"
#include "mc2fmt.h"
#include "Gates/gate.h"
#include "vfs.h"
#include "../GameOS/gameos/load_scope.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include <filesystem>
#include <unordered_map>
#include <set>
#include <bit>
#include <array>

namespace unit_icons {
namespace {
Registry registry;
DWORD texture = 0;
std::set<std::string> warned;
// Per-instance damage overlays live on small pages so a damage lock never touches the big source atlas.
constexpr int kDamageSlots = 240, kDamagePerPage = 16, kDamageEdge = 256, kDamageCols = 4;
constexpr int kDamagePages = kDamageSlots / kDamagePerPage;
std::vector<Icon> damageIcons;
DWORD damagePages[kDamagePages]{};
std::map<std::string, AssetScale::Vec2> sourceScale;
std::map<std::string, int> namedPriority;
PortraitManifest portraits;

struct Pixels { int w = 0, h = 0; DWORD logicalW = 0, logicalH = 0; std::vector<uint32_t> data; };
Pixels load(std::string path, bool hud = false) {
    Pixels out;
    if (!fileExists(path.c_str())) return out;
    if (hud) {
        // Damage colours are exact palette values; a cooked BC7 sidecar must not quantize them.
        File file;
        if (file.open(path.c_str()) != NO_ERR || file.getLength() <= 0 || file.getLength() > 64 * 1024 * 1024) return out;
        std::vector<uint8_t> bytes(file.getLength());
        if (file.read(bytes.data(), static_cast<long>(bytes.size())) != bytes.size()) return out;
        auto image = mc2tex::decodeMemory(bytes.data(), bytes.size(), path.c_str(), gos_Texture_Alpha, 0);
        if (!image) return out;
        out.w = image->width; out.h = image->height;
        out.data.resize(static_cast<size_t>(out.w) * out.h);
        const int stride = image->layout == mc2tex::PixelLayout::RGB8 ? 3 : 4;
        for (size_t i = 0; i < out.data.size(); ++i) {
            const auto* p = image->pixels.data() + i * stride;
            out.data[i] = (static_cast<uint32_t>(stride == 4 ? p[3] : 255) << 24) | (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
        }
        return out;
    }
    const DWORD handle = mc2::textures::load(path.c_str(), gos_Texture_Keyed, 0);
    auto image = mc2::textures::image(handle);
    mc2::textures::logicalSize(handle, out.logicalW, out.logicalH);
    mc2::textures::release(handle);
    if (!image || image->isCompressed || image->pixels.size() < static_cast<size_t>(image->width) * image->height * 4) return out;
    out.w = image->width; out.h = image->height;
    out.data.resize(static_cast<size_t>(out.w) * out.h);
    for (size_t i = 0; i < out.data.size(); ++i) {
        const auto* p = image->pixels.data() + i * 4;
        out.data[i] = (static_cast<uint32_t>(p[3]) << 24) | (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
    }
    return out;
}

// A pack's copy of the stock list sheet (compat-core ships its MC2X sheet under that name) is laid out differently
// from the stock one: it cannot be sliced by the stock template's cells. The pack's chassis use its own
// mc2x_mechicons.tga; stock chassis read the install's stock sheet, registered below as "stock/<path>".
bool packCopyOfStockSheet(std::string_view path) {
    return path == "data/art/mcui_gn_mechicons.tga" && modOwned(LookupModPriority(std::string(path).c_str()));
}

// The stock sheet's own pixels from the fast files, bypassing a mod's replacement.
void addStockSheet(std::string_view view, int cw, int ch) {
    const std::string path(view);
    if (!packCopyOfStockSheet(path) || sourceScale.contains("stock/" + path)) return;
    for (long i = 0; i < numFastFiles; ++i) {
        const auto* info = fastFiles[i]->getFilesInfo();
        for (long j = 0; j < fastFiles[i]->getNumFiles(); ++j) {
            if (canonical(info[j].pfe->name) != path) continue;
            const long handle = fastFiles[i]->openFast(info[j].pfe->hash, info[j].pfe->name);
            if (handle < 0) return;
            std::vector<uint8_t> bytes(static_cast<size_t>(fastFiles[i]->sizeFast(handle)));
            const bool read = !bytes.empty() && fastFiles[i]->readFast(handle, bytes.data(), static_cast<DWORD>(bytes.size())) == static_cast<long>(bytes.size());
            fastFiles[i]->closeFast(handle);
            if (!read) return;
            auto image = mc2tex::decodeMemory(bytes.data(), bytes.size(), path.c_str(), gos_Texture_Alpha, 0);
            if (!image || image->pixels.size() < static_cast<size_t>(image->width) * image->height * 4) return;
            std::vector<uint32_t> data(static_cast<size_t>(image->width) * image->height);
            for (size_t k = 0; k < data.size(); ++k) {
                const auto* p = image->pixels.data() + k * 4;
                data[k] = (static_cast<uint32_t>(p[3]) << 24) | (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
            }
            sourceScale["stock/" + path] = {1.f, 1.f};
            registry.sheet("stock/" + path, data, image->width, image->height, cw, ch);
            return;
        }
    }
}

void addSheet(std::string path, int cw, int ch, int stripRows = 0) {
    graphics::pump_loading_events();
    if (!stripRows && sourceScale.contains(path)) return;
    if (!stripRows && packCopyOfStockSheet(path)) { addStockSheet(path, cw, ch); sourceScale[path] = {1.f, 1.f}; return; }
    auto src = load(path, stripRows != 0);
    if (src.data.empty()) return;
    if (stripRows) {
        // Height declares the authored scale; width may add or remove icon columns.
        const float scale = static_cast<float>(src.h) / (ch * stripRows);
        const AssetScale::Vec2 f{scale, scale};
        int cols = static_cast<int>(src.w / (cw * f.x) + .01f);
        int rows = stripRows;
        while (cols > 0 && static_cast<int>((cols - 1) * cw * f.x) + static_cast<int>((cw - 1) * f.x) >= src.w) --cols;
        while (rows > 0 && static_cast<int>((rows - 1) * ch * f.y) + static_cast<int>((ch - 1) * f.y) >= src.h) --rows;
        const int w = cols * cw, h = rows * ch;
        std::vector<uint32_t> sampled(static_cast<size_t>(w) * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int sx = static_cast<int>((x / cw) * cw * f.x) + static_cast<int>((x % cw) * f.x);
                const int sy = static_cast<int>((y / ch) * ch * f.y) + static_cast<int>((y % ch) * f.y);
                sampled[static_cast<size_t>(y) * w + x] = src.data[static_cast<size_t>(sy) * src.w + sx];
            }
        registry.sheet(path, sampled, w, h, cw, ch, true);
    } else {
        const float sx = src.logicalW ? static_cast<float>(src.w) / src.logicalW : 1.f;
        const float sy = src.logicalH ? static_cast<float>(src.h) / src.logicalH : 1.f;
        sourceScale[path] = {sx, sy};
        registry.sheet(path, src.data, src.w, src.h, static_cast<int>(cw * sx), static_cast<int>(ch * sy));
    }
}

void layoutSheet(std::string layout, std::string block) {
    FitIniFile file;
    if (file.open(layout.c_str()) != NO_ERR || file.seekBlock(block.c_str()) != NO_ERR) return;
    long w = 0, h = 0;
    char name[256]{};
    if (file.readIdLong("Width", w) != NO_ERR || file.readIdLong("Height", h) != NO_ERR ||
        file.readIdString("FileName", name, sizeof(name) - 1) != NO_ERR || w <= 0 || h <= 0) return;
    std::string path = "data/art/" + canonical(name);
    if (!path.ends_with(".tga") && !path.ends_with(".png")) path += ".tga";
    addSheet(path, static_cast<int>(w), static_cast<int>(h));
}

void collect(mc2::czstring key, void* data) {
    auto path = canonical(key);
    if ((path.ends_with(".tga") || path.ends_with(".png")) &&
        (path.starts_with("data/art/mechicons/") || path.starts_with("data/art/pilots/")))
        static_cast<std::set<std::string>*>(data)->insert(std::move(path));
}

void collectStrip(mc2::czstring key, void* data) {
    const auto path = canonical(key);
    if (path.starts_with("data/art/") && path.ends_with(".tga") && path.find('/', 9) == std::string::npos && path.find("_hud_") != std::string::npos)
        static_cast<std::set<std::string>*>(data)->insert(path);
}

// Manifests: the stock data/art/pilots/manifest.json, then each mounted mod's manifest.<mod>.json, lowest VFS rank first so the
// active mod's rows win.
void collectManifest(mc2::czstring key, void* data) {
    const auto path = canonical(key);
    if (path.starts_with("data/art/pilots/manifest.") && path.ends_with(".json"))
        static_cast<std::set<std::string>*>(data)->insert(path);
}
void loadPortraitManifests() {
    portraits = {};
    std::set<std::string> found;
    EnumerateModFiles("data/art/pilots/", collectManifest, &found);
    found.insert("data/art/pilots/manifest.json");
    std::vector<std::pair<int, std::string>> order;
    for (const auto& path : found) order.emplace_back(path == "data/art/pilots/manifest.json" ? 1 << 20 : LookupModPriority(path.c_str()), path);
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return std::get<0>(a) > std::get<0>(b); });
    for (const auto& [rank, path] : order) {
        File file;
        if (!fileExists(path.c_str()) || file.open(path.c_str()) != NO_ERR || file.getLength() <= 0 || file.getLength() > 4 * 1024 * 1024) continue;
        std::string text(static_cast<size_t>(file.getLength()), '\0');
        if (file.read(reinterpret_cast<uint8_t*>(text.data()), static_cast<long>(text.size())) != text.size() || !portraits.merge(text))
            mc2::fmt::print_out("[PILOT_PORTRAIT] unreadable manifest {}\n", path);
    }
    mc2::fmt::print_out("[PILOT_PORTRAIT] manifests={} pilots={} default={}\n", order.size(), portraits.files.size(), portraits.defaultFile);
}
void init(std::string first = {}, int cw = 25, int ch = 30) {
    if (texture) return;
    loadPortraitManifests();
    MC2_LOAD_SCOPE("icons.init");
    std::vector<uint32_t> missing(16 * 16);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) missing[y * 16 + x] = ((x / 4 + y / 4) % 2) ? 0xffff00ff : 0xff202020;
    registry.add("missing", 16, 16, missing);
    // These existing FITs describe the authored grid, independently of displayed widget size.
    layoutSheet("data/art/mcl_gn_availablemechentry.fit", "Static1");
    layoutSheet("data/art/mc2x_availablemechentry.fit", "Static1");
    layoutSheet("data/art/mcl_gn_deploymentteams.fit", "MechEntryIcon");
    for (const auto* name : {"data/art/mcui_gn_mechicons.tga", "data/art/mc2x_mechicons.tga", "data/art/x_mc2x_mechicons.tga"})
        addSheet(name, first == name ? cw : 25, first == name ? ch : 30);
    if (!first.empty() && !sourceScale.contains(first)) addSheet(first, cw, ch);
    for (int width : {640, 800, 1024})
        for (bool vehicle : {false, true}) {
            const auto hud = hudIconSource(width, width, vehicle);
            addSheet(hud.sheet, hud.width, hud.height, vehicle ? 1 : 2);
        }

    std::set<std::string> loose;
    std::error_code ec;
    // The VFS lists loose AND packed (paks/loose.mc2pak) files: a deployed install keeps the stock portraits only in the pack.
    for (const char* dir : {"data/art/mechicons/", "data/art/pilots/"})
        for (const auto& entry : mc2::vfs::enumerate(dir, {}, true)) collect(entry.key.c_str(), &loose);
    EnumerateModFiles("data/art/mechicons/", collect, &loose);
    EnumerateModFiles("data/art/pilots/", collect, &loose);
    for (long i = 0; i < numFastFiles; ++i) {
        const auto* info = fastFiles[i]->getFilesInfo();
        for (long j = 0; j < fastFiles[i]->getNumFiles(); ++j) collect(info[j].pfe->name, &loose);
    }
    uint64_t decodeKey = iconDecodeVersion;
    bool cacheable = true;
    { MC2_LOAD_SCOPE("icons.key");
      for (const auto& path : loose) {
        const auto digest = mc2::vfs::contentDigest(path);
        cacheable = cacheable && digest != 0;
        decodeKey = iconDecodeKey(decodeKey, path, digest, LookupModPriority(path.c_str()));
      }
    }
    // These are exact decoded source pixels, independent of resolution, sheet
    // layout and atlas coordinates. Packing and all texture mutations stay here.
    std::array<char, 1024> userDir{};
    const std::string cacheDir = gos_GetUserDataDirectory(userDir)
        ? (std::filesystem::path(userDir.data()) / "cache" / "icons").generic_string() : std::string{};
    Registry cachedIcons;
    std::map<std::string, int> cachedRanks;
    const bool cacheHit = [&] {
        MC2_LOAD_SCOPE("icons.cacheRead");
        if (!cacheable) return false;
        const auto bytes = mc2cache::readEntry(cacheDir, iconDecodeKind, decodeKey);
        return bytes && decodeIcons(*bytes, decodeKey, cachedIcons, cachedRanks);
    }();
    { MC2_LOAD_SCOPE("icons.decode");
      for (const auto& path : loose) {
        graphics::pump_loading_events();
        const bool pilot = path.starts_with("data/art/pilots/");
        auto relative = path.substr(std::string(pilot ? "data/art/pilots/" : "data/art/mechicons/").size());
        relative = relative.substr(0, relative.find_last_of('.'));
        const std::string key = pilot ? "pilot/" + relative : relative.starts_with("hud/") ? relative : "mech/" + relative;
        const int priority = LookupModPriority(path.c_str());
        if (namedPriority.contains(key) && namedPriority[key] <= priority) continue;
        const bool raw = key.starts_with("hud/") || pilot;
        Pixels src;
        if (raw && cachedRanks.contains(key) && cachedRanks.at(key) == priority) {
            auto& icon = cachedIcons.icons.at(key);
            src.w = icon.width; src.h = icon.height;
            src.data = std::move(icon.pixels);
        } else src = load(path, raw);
        if (!src.data.empty() && key.starts_with("mech/")) {
            // A named icon is one cell: a sheet that reached the named path contributes its first.
            const auto [cw, ch] = firstCell(src.w, src.h, src.data);
            if (cw != src.w || ch != src.h) {
                mc2::fmt::print_out("[ICON_REGISTRY] {} is a {}x{} sheet; using its first {}x{} cell\n", key, src.w, src.h, cw, ch);
                src.data = topLeft(src.w, src.data, cw, ch);
                src.w = cw; src.h = ch;
            }
        }
        if (!src.data.empty() && registry.add(key, src.w, src.h, src.data)) {
            namedPriority[key] = priority;
        } else if (raw) cacheable = false;
      }
      if (!cacheHit && cacheable) {
        auto rawRanks = namedPriority;
        std::erase_if(rawRanks, [](const auto& item) {
            const auto& [key, rank] = item;
            return !key.starts_with("hud/") && !key.starts_with("pilot/");
        });
        mc2cache::writeEntry(cacheDir, iconDecodeKind, decodeKey, encodeIcons(registry, rawRanks, decodeKey));
      }
    }
    // Package chassis (BT2018) and mod chassis without their own art ship HUD strips <stem>_hud_<W>x<H>.tga cooked from their model
    // (tools/bt2018_mechs/render_icons.py) in stock's own palette: row 0 is the front view, the logistics icon for the tier whose
    // HUD cell has that size.
    { std::set<std::string> strips;
      for (std::filesystem::directory_iterator it("data/art", ec), end; !ec && it != end; it.increment(ec))
          if (it->is_regular_file()) collectStrip(it->path().generic_string().c_str(), &strips);
      EnumerateModFiles("data/art/", collectStrip, &strips);
      for (const auto& path : strips) {
        const auto sizeAt = path.rfind("_hud_");
        const std::string stem = path.substr(9, sizeAt - 9), size = path.substr(sizeAt + 5, path.size() - sizeAt - 9);
        for (int width : {640, 800, 1024}) {
            const auto hud = hudIconSource(width, width);
            if (std::format("{}x{}", hud.width, hud.height) != size) continue;
            auto src = load(path, true);
            if (src.data.empty() || src.h < 2) continue;
            src.data.resize(static_cast<size_t>(src.w) * (src.h / 2));   // row 0 = front view, already in stock's palette
            const std::string key = std::format("hud/{}/front/{}", std::filesystem::path(hud.sheet).stem().string(), stem);
            const int priority = LookupModPriority(path.c_str());
            if (registry.add(key, src.w, src.h / 2, src.data)) namedPriority[key] = priority;
        }
      }
    }
    mc2::fmt::print_out("[ICON_DECODE_CACHE] {} key={:016x} sources={}\n", cacheHit ? "hit" : "miss", decodeKey, loose.size());
    damageIcons.resize(kDamageSlots);
    for (int i = 0; i < kDamageSlots; ++i) {
        const int cell = i % kDamagePerPage;
        damageIcons[i] = {40, 48, 1 + cell % kDamageCols * 42, 1 + cell / kDamageCols * 50, {}, {}};
    }
    std::vector<uint32_t> blankPage(static_cast<size_t>(kDamageEdge) * kDamageEdge, 0);
    for (DWORD& page : damagePages) {
        page = mc2::textures::fromRawPixels(std::bit_cast<DWORD*>(blankPage.data()), gos_Texture_Alpha, 0, kDamageEdge);
        mc2::textures::adoptOwned(page);
    }
    const bool packed = [&] { MC2_LOAD_SCOPE("icons.pack"); return registry.pack(); }();
    if (!packed || registry.edge > 8192) {
        mc2::fmt::print_err("[ICON_REGISTRY] atlas exceeds texture source capacity; using placeholder\n");
        std::erase_if(registry.icons, [](const auto& item) {
            const auto& [key, icon] = item;
            return key != "missing";
        });
        registry.pack();
    }
    texture = mc2::textures::fromRawPixels(std::bit_cast<DWORD*>(registry.atlas.data()), gos_Texture_Alpha, 0, registry.edge, 4, "generated/hud/icon-registry");
    mc2::textures::adoptOwned(texture);
    mc2::fmt::print_out("[ICON_REGISTRY] icons={} atlas={}x{}\n", registry.icons.size(), registry.edge, registry.edge);
    if (false || false) {
        std::filesystem::create_directories("debug_state", ec);
        FILE* dump = fopen("debug_state/icon_registry.tga", "wb");
        if (dump) {
            unsigned char header[18] = {0, 0, 2};
            header[12] = header[14] = registry.edge & 255;
            header[13] = header[15] = registry.edge >> 8;
            header[16] = 32; header[17] = 0x28;
            fwrite(header, 1, sizeof(header), dump);
            fwrite(registry.atlas.data(), sizeof(uint32_t), registry.atlas.size(), dump);
            fclose(dump);
        }
        for (const auto& [key, icon] : registry.icons)
            mc2::fmt::print_out("[ICON_RECT] key={} x={} y={} w={} h={}\n", key, icon.x, icon.y, icon.width, icon.height);
    }
}

const Icon& resolve(std::string key) {
    if (const Icon* icon = registry.find(key)) return *icon;
    const auto [position, inserted] = warned.insert(key);
    if (inserted)
        mc2::fmt::print_err("[ICON_REGISTRY] missing key={} (placeholder)\n", key);
    return *registry.find("missing");
}

// The VFS keys a file by its "data/..." tail; a chassis CSV path may carry the install root in front.
std::string dataKey(std::string_view path) {
    const auto at = path.rfind("data/");
    return std::string(at == std::string_view::npos ? path : path.substr(at));
}

// sheetCellPick's two source checks: an install chassis under a pack's replacement of the stock sheet, and an MC2X bay picture
// ranked at or above the sheet.
bool cellStockServes(std::string_view stem, std::string_view sheet) {
    return !modOwned(LookupModPriority(std::format("data/objects/{}.csv", stem).c_str())) && modOwned(LookupModPriority(canonical(std::string(sheet)).c_str()));
}
bool cellBayServes(std::string_view stem, std::string_view sheet, bool vehicle) {
    const auto found = namedPriority.find(std::format("mech/{}", stem));
    if (found == namedPriority.end()) return false;
    const auto& [key, rank] = *found;
    return bayPictureServes(vehicle, rank, LookupModPriority(std::string(sheet).c_str()));
}
// The keys both vehicle lookups (apply, blit) search for a stem, at this window size.
std::vector<std::string> vehicleKeys(std::string_view stem) {
    const auto strip = [](bool vehicle) { return std::filesystem::path(hudIconSource(Environment.drawableWidth, Environment.screenWidth, vehicle).sheet).stem().string(); };
    return vehicleHudKeys(stem, strip(false), strip(true));
}
}

// Order: the mod's own art (CSV stem, then the author's MechName) -> its own HUD front art -> a sheet cell the
// same source declares -> the placeholder. One cell, fitted to the template's rect.
bool apply(aObject& widget, const aObject& source, long index, const Subject& subject) {
    const char* name = mc2::textures::name(source.getTextureHandle());
    const std::string sheet = canonical(name ? name : "missing");
    init(sheet, static_cast<int>(source.width()), static_cast<int>(source.height()));
    // A vehicle's own cell (IconIndex in the vehicle strip, a [Vehicles] number in mc2x_mechicons): the cell its salvage row draws.
    const bool ground = groundVehicleRules(subject);
    const std::string ownSheet = ground && index >= 0 ? unitSheet(subject.sheet, Environment.drawableWidth, Environment.screenWidth) : std::string{};
    if (subject.vehicle && subject.sheet.empty() && index <= 0) index = -1;   // no vehicle cell: the silhouette below, never mech sheet cell 0
    const auto vehicleArt = [&](std::string_view key) {
        const auto found = namedPriority.find(canonical(std::string(key)));
        if (found == namedPriority.end()) return namedHudServesVehicle(ground, kBaseRank);
        const auto& [file, rank] = *found;
        return namedHudServesVehicle(ground, rank);
    };
    Query query;
    query.stem = canonical(std::filesystem::path(subject.file).stem().string());
    query.name = canonical(subject.name);
    query.sheet = sheet;
    query.index = index;
    query.dataRank = LookupModPriority(dataKey(subject.file).c_str());
    query.sheetRank = LookupModPriority(sheet.c_str());
    const auto tiered = [&](std::string_view stem, bool vehicle) {
        const auto hud = hudIconSource(Environment.drawableWidth, Environment.screenWidth, vehicle);
        return std::format("hud/{}/front/{}", std::filesystem::path(hud.sheet).stem().string(), stem);
    };
    // The front art at the size the mission's MechIcon draws (hudIconSource, not the template's rectangle), picked as blit picks it (hudFrontKey):
    // a helicopter's authored size wins here too, and a stock mech keeps the high-detail source the bay scales.
    const auto frontRank = [&](std::string_view key) -> int {
        const std::string name(key);
        const auto found = namedPriority.find(canonical(name));
        if (found == namedPriority.end() || !registry.find(name)) return 1000001;
        const auto& [file, rank] = *found;
        return namedHudServesVehicle(ground, rank) ? rank : 1000001;
    };
    const auto frontSource = hudIconSource(Environment.drawableWidth, Environment.screenWidth);
    query.hud = {hudFrontKey("front", query.stem, static_cast<int>(frontSource.width), static_cast<int>(frontSource.height), frontRank),
                 tiered(query.stem, false), tiered(query.stem, true)};
    std::erase_if(query.hud, [&](std::string_view key) { return !vehicleArt(key); });
    query.vehicle = ground;
    // The template's sheet numbers mechs: a vehicle takes its own cell unless a mod brings art of its own, by the salvage row's lookup.
    auto pick = ownSheet.empty() ? registry.select(namedPriority, query)
        : registry.vehicleArt(namedPriority, vehicleKeys(query.stem), ownSheet, index, query.stem, cellStockServes(query.stem, ownSheet),
                              cellBayServes(query.stem, ownSheet, true), LookupModPriority(ownSheet.c_str()));
    const Icon* icon = pick.icon;
    // A chassis is one chassis whichever source owns its CSV: an MCO Atlas uses stock's Atlas art, an MCO Crab the bt2018 Crab.
    // Match by chassis name across sources, never by VFS rank, before any generic fallback.
    const auto byChassis = [&](std::string_view base) -> const Icon* {
        const std::string chassis(base);
        for (const auto& key : {"hud/front/" + chassis, tiered(base, false), tiered(base, true), tiered("bt2018_" + chassis, false), tiered("bt2018_" + chassis, true)})
            if (const Icon* found = vehicleArt(key) ? registry.find(key) : nullptr) return found;
        return nullptr;
    };
    if (!icon && ownSheet.empty()) {
        const std::string base = query.stem.starts_with("bt2018_") ? query.stem.substr(7) : query.stem;
        // A mod chassis without its own art (MCO Ranger, Assault Copter...) finds the strip cooked from its model
        // (tools/bt2018_mechs/mod_icons.py); its sheet index numbers the mod's sheet, never a stock HUD cell.
        if ((icon = byChassis(base)) || (icon = byChassis(query.name))) pick.hud = icon;
    }
    // A stock chassis under a pack's replacement of the stock sheet: the stock sheet's own cell.
    if (!icon && !modOwned(query.dataRank) && modOwned(query.sheetRank) && !subject.vehicle) {
        icon = registry.find(legacyKey("stock/" + sheet, index)); pick.own = icon != nullptr;
    }
    // A mod chassis numbers the MC2X sheet its mod ships. A template that draws from another sheet (the deployment
    // slot) cannot serve that index, so take the cell from the mod's own sheet instead of a class silhouette (Omega drew Atlas).
    if (!icon && ownSheet.empty() && modOwned(query.dataRank)) {
        const std::string modSheet = "data/art/mc2x_mechicons.tga";
        if ((modSheet != sheet || subject.vehicle) && modOwned(LookupModPriority(modSheet.c_str()))) { icon = registry.find(legacyKey(modSheet, index)); pick.own = icon != nullptr; }
    }
    if (!icon) {
        if (const auto [position, inserted] = warned.insert("no-icon:" + query.stem); inserted && mc2_diag::tagRequested("ICON_REGISTRY"))
            mc2::fmt::print_err("[ICON_REGISTRY] no art for chassis {} index={} (class fallback)\n", query.stem, index);
        // No source has art for this chassis: a stock silhouette of its class (copter, tank or weight class), never the
        // missing-texture checkerboard and never a mech standing in for a vehicle.
        // A ground vehicle: vehicle strip cell 0 (a tank); foot infantry: the MC2X soldier cell. The install's named "bulldog" and
        // "infantry" pictures are helicopters.
        std::string cls = "bushwacker";
        const bool copter = query.name.find("copter") != std::string::npos || query.name.find("vtol") != std::string::npos;
        if (subject.vehicle && copter)
            cls = "mediumcopter";
        else if (subject.vehicle)
            cls.clear();
        else
            cls = subject.tons < 40 ? "jenner" : subject.tons < 60 ? "bushwacker" : subject.tons < 80 ? "catapult" : "atlas";
        const Icon* generic = !cls.empty() ? registry.find("hud/front/" + cls)
            : subject.foot && registry.find(legacyKey("data/art/mc2x_mechicons.tga", 28)) ? registry.find(legacyKey("data/art/mc2x_mechicons.tga", 28))
            : registry.find(unitCellKey(kVehicleStrip, 0, Environment.drawableWidth, Environment.screenWidth));
        if (generic) { icon = generic; pick.hud = generic; }
        else icon = registry.find("missing");
    }
    if (widget.getTextureHandle() != texture) widget.setTexture(mc2::textures::retain(texture));
    widget.setFileWidth(static_cast<float>(registry.edge)); widget.setFileHeight(static_cast<float>(registry.edge));
    // aObject adds 0.1 texel; preserve its old logical-pixel bias on upscaled art.
    const auto scale = pick.hud || pick.own ? AssetScale::Vec2{1.f, 1.f} : sourceScale[sheet];
    int left = 0, top = 0, right = icon->width, bottom = icon->height;
    if (pick.named) {
        // Loose icons can contain a mech in one corner of a larger black canvas.
        int minX = right, minY = bottom, maxX = 0, maxY = 0;
        for (int y = 0; y < bottom; ++y) {
            for (int x = 0; x < right; ++x) {
                const auto pixel = icon->pixels[static_cast<size_t>(y) * right + x];
                if (!(pixel >> 24) || !(pixel & 0x00ffffffu)) continue;
                minX = std::min(minX, x);
                minY = std::min(minY, y);
                maxX = std::max(maxX, x + 1);
                maxY = std::max(maxY, y + 1);
            }
        }
        if (minX < maxX && minY < maxY) {
            left = minX;
            top = minY;
            right = maxX;
            bottom = maxY;
        }
    }
    const float biasX = .1f * scale.x - .1f, biasY = .1f * scale.y - .1f;
    widget.setUVs(icon->x + left + biasX, icon->y + top + biasY,
                  icon->x + right + biasX, icon->y + bottom + biasY);
    fitWidget(widget, static_cast<int>(source.width()), static_cast<int>(source.height()), right - left, bottom - top);
    const bool fullColor = pick.hud || pick.named;
    if (fullColor) widget.setColor(0xffffffff);
    return fullColor;
}

void blit(std::string sheet, long index, bool back, uint32_t* dest, int stride, int width, int height, std::string chassis) {
    init();
    const std::string key = legacyKey(canonical(sheet) + (back ? "/back" : ""), index);
    const auto stem = canonical(std::filesystem::path(chassis).stem().string());
    // Stock ships one source per mech side (hud/front, hud/back); the draw size is picked below.
    // A mod that still ships tiered hud/<sheet>/... files keeps working; the better VFS rank wins.
    const std::string side = back ? "back" : "front";
    const std::string tiered = std::format("hud/{}/{}/{}", canonical(std::filesystem::path(sheet).stem().string()), side, stem);
    // A vehicle draws its strip cell unless a mod owns a named picture for it (namedHudServesVehicle).
    const bool vehicle = isVehicleStrip(sheet);
    const auto rankOf = [vehicle](std::string k) {
        return namedPriority.contains(k) && registry.find(k) && namedHudServesVehicle(vehicle, namedPriority.at(k)) ? namedPriority.at(k) : 1000001;
    };
    const Icon* found = nullptr;
    if (vehicle && !back) {
        // A vehicle's front: one lookup with storage, purchase and deployment (apply): its named HUD art, else its sheet cell.
        found = registry.vehicleArt(namedPriority, vehicleKeys(stem), canonical(sheet), index, stem, cellStockServes(stem, sheet),
                                    cellBayServes(stem, sheet, true), LookupModPriority(sheet.c_str())).icon;
    } else {
        // Authored art for exactly this draw size (hud/<side>/<stem>@WxH) beats resampling the single source.
        const std::string frontKey = hudFrontKey(side, stem, width, height, rankOf);
        const int singleRank = rankOf(frontKey), tieredRank = rankOf(tiered);
        if (tieredRank < singleRank && !warned.contains("tiered-hud:" + tiered)) {
            warned.insert("tiered-hud:" + tiered);
            mc2::fmt::print_out("[ICON_REGISTRY] tiered mod HUD icon {} overrides the single-source icon\n", tiered);
        }
        found = registry.lookupHud(frontKey, tiered, singleRank, tieredRank, key, LookupModPriority(sheet.c_str()));
        // The sheet's cell, a stock cell under a pack's sheet, an MC2X bay picture, the mc2x_mechicons cell (sheetCellPick, as storage draws).
        if (!found && !back) {
            const std::string pickKey = sheetCellPick(canonical(sheet), index, stem, cellStockServes(stem, sheet), cellBayServes(stem, sheet, vehicle),
                [](std::string_view k) { return registry.find(std::string(k)) != nullptr; });
            found = pickKey.empty() ? nullptr : registry.find(pickKey);
        }
    }
    // No art for this chassis on this side: a class silhouette (as the front lookup does), never the missing-texture checkerboard.
    // A ground vehicle takes strip cell 0 (a tank), as storage does; the install's named "infantry" picture is a helicopter.
    const bool silhouette = !found;
    if (!found) {
        const bool air = stem.find("copter") != std::string::npos || stem.find("vtol") != std::string::npos;
        const bool foot = stem.find("trooper") != std::string::npos || stem.find("battlearmor") != std::string::npos ||   // not "armored..." vehicles
 stem.find("elemental") != std::string::npos;
        if (vehicle && !air && !back) found = registry.find(legacyKey(canonical(sheet), 0));
        if (!found) found = registry.find("hud/" + side + "/" + (air ? "mediumcopter" : foot ? "infantry" : "bushwacker"));
    }
    const auto& icon = found ? *found : resolve(key);
    resampleIcon(icon, dest, stride, width, height);
    // The back paperdoll keeps only the rear-torso key colour (MechIcon::setDrawBack): the silhouette's own blues would all be
    // cleared, leaving specks, so its opaque pixels take that colour.
    if (silhouette && back)
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                uint32_t& pixel = dest[static_cast<size_t>(y) * stride + x];
                if ((pixel >> 24) >= 0x80 && (pixel & 0xffffff) != 0) pixel = 0xff505050;
            }
}

namespace {
bool firstWarning(std::string tag) { const auto [at, fresh] = warned.insert(std::move(tag)); return fresh; }
std::map<std::string, std::string> pilotKeyByName;   // callsign/name -> profile stem, for a pilot restored from a save (name only)
}

void registerPilotName(std::string_view name, std::string_view stem) {
    if (!name.empty() && !stem.empty()) pilotKeyByName[PortraitManifest::lower(name)] = PortraitManifest::lower(stem);
}
std::string pilotKeyFromName(std::string_view name) {
    const auto key = PortraitManifest::lower(name);
    if (pilotKeyByName.contains(key)) return pilotKeyByName.at(key);
    if (!key.empty() && firstWarning("noname:" + key))
        mc2::fmt::print_out("[PILOT_PORTRAIT] pilot name '{}' has no portrait key; default portrait\n", name);
    return {};
}

const Icon* pilotPortrait(std::string_view pilotKey) {
    init();
    if (pilotKey.empty()) {
        // A unit with no pilot profile: the default portrait, nothing to report.
    } else if (const auto file = portraits.find(pilotKey); !file.empty()) {
        const auto key = PortraitManifest::iconKey(file);
        if (const Icon* icon = namedPriority.contains(key) ? registry.find(key) : nullptr) return icon;
        if (firstWarning("file:" + std::string(pilotKey)))
            mc2::fmt::print_out("[PILOT_PORTRAIT] pilot '{}' maps to missing file {}; default portrait\n", pilotKey, file);
    } else if (firstWarning("unmapped:" + std::string(pilotKey))) {
        mc2::fmt::print_out("[PILOT_PORTRAIT] pilot '{}' has no manifest entry; default portrait\n", pilotKey);
    }
    const auto key = PortraitManifest::iconKey(portraits.defaultFile);
    return !portraits.defaultFile.empty() && namedPriority.contains(key) ? registry.find(key) : nullptr;
}

bool pilotPortraitUV(std::string_view pilotKey, unsigned long& sourceId, float& u0, float& v0, float& u1, float& v1) {
    const Icon* icon = pilotPortrait(pilotKey);
    if (!icon || !texture || registry.edge <= 0) return false;
    const float edge = static_cast<float>(registry.edge);
    u0 = icon->x / edge; u1 = (icon->x + icon->width) / edge;
    v0 = icon->y / edge; v1 = (icon->y + icon->height) / edge;
    sourceId = mc2::textures::sourceId(texture);
    return true;
}

bool applyPilotPortrait(aObject& widget, std::string_view pilotKey) {
    const Icon* icon = pilotPortrait(pilotKey);
    if (!icon || !texture) return false;
    if (widget.getTextureHandle() != texture) widget.setTexture(mc2::textures::retain(texture));
    widget.setFileWidth(static_cast<float>(registry.edge)); widget.setFileHeight(static_cast<float>(registry.edge));
    widget.setUVs(static_cast<float>(icon->x), static_cast<float>(icon->y),
                  static_cast<float>(icon->x + icon->width), static_cast<float>(icon->y + icon->height));
    return true;
}

const Icon& damageRect(long slot) {
    init();
    if (slot < 0 || slot >= kDamageSlots) return resolve("damage/" + std::to_string(slot));
    return damageIcons[slot];
}

// The page that holds this slot's rect; rect x/y are page-local.
unsigned long damageTexture(long slot) {
    init();
    return mc2::textures::sourceId(damagePages[std::clamp<long>(slot, 0, kDamageSlots - 1) / kDamagePerPage]);
}

void shutdown() {
    if (texture) mc2::textures::releaseOwned(texture);
    for (DWORD& page : damagePages) {
        if (page) mc2::textures::releaseOwned(page);
        page = 0;
    }
    texture = 0; registry = {}; damageIcons.clear(); sourceScale.clear(); namedPriority.clear(); warned.clear();
    pilotKeyByName.clear();
}
}
