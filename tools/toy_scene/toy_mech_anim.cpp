#include "toy_mech_anim.h"
#ifdef ENABLE_ASSIMP_IMPORTER
// Linked in place of mclib's importer object for this executable only.
#include "mclib/assimp_importer.cpp"
#include "code/sim_tick_clock.h"
#include "mclib/inifile.h"
#include "mclib/mech3d.h"
#include "gos_mech_batcher.h"
#include <SDL3/SDL.h>
#include <filesystem>
#include <fstream>
#include <cstdlib>

extern float worldUnitsPerMeter;

namespace toy_anim {
namespace fs = std::filesystem;
namespace {
constexpr const char* names[] = {"walk", "run", "reverse", "turn", "stand"};
constexpr int gestures[] = {GestureWalk, GestureRun, GestureReverse, GestureStand, GestureStand};
constexpr float tick = mc2::sim::kTickSecondsF;
Options opt;
int gait, frames;
float requested;
std::vector<fs::path> files;
size_t current;
fs::path output;
std::vector<unsigned char> sheet;

bool fail(const char* message) {
    std::fprintf(stderr, "mech viewer: %s\n", message);
    return false;
}

struct Player {
    std::unique_ptr<Mech3DAppearanceType> stock;
    std::unique_ptr<TG_TypeMultiShape> model;
    std::unique_ptr<TG_MultiShape> shape;
    ImportedAnimEntry* entry = nullptr;
    DWORD texture = 0xffffffffu;
    float declared[MaxGestures]{};
    std::string clip;
    float speed{}, duration{}, cycle{}, travel{}, gain{}, height{};
    const mc2clip::DistanceCurve* curve = nullptr;
    mc2::sim::ImportedAnimState prev, sim;
    unsigned stamp = 0;
    int ticks = 0;
    float elapsed = 0;
    bool paused = false, step = false;
    Uint64 last = 0;

    ~Player() {
        if (texture != 0xffffffffu) mc2::textures::release(texture);
        if (model) mc2mechanim::UnregisterImportedType(model.get());
    }

    bool load(fs::path file, bool draw) {
        auto dir = file.parent_path();
        if (file.extension() == ".glb") {
            model = std::make_unique<TG_TypeMultiShape>();
            if (ImportGeometryFromFile(file.generic_string().c_str(), model.get()) != 0 ||
                !mc2mechanim::ImportedGpuTypeInfo(model.get(), nullptr, nullptr)) return fail("no skinned GPU model");
            for (auto& e : g_importedAnims) if (e.multi == model.get()) entry = &e;
            if (!entry || !entry->pinnedClip.empty()) return fail("missing animation or forced clip");
            auto ini = file;
            ini.replace_extension(".ini");
            if (!fs::exists(ini)) {
                ini = dir.parent_path() / (dir.filename().string() + "_" + ini.filename().string());
                dir = dir.parent_path();
            }
            FitIniFile fit;
            if (fit.open(ini.generic_string().c_str()) == NO_ERR) {
                for (int id : gestures)
                    if (fit.seekBlock(("Gestures" + std::to_string(id)).c_str()) == NO_ERR)
                        fit.readIdFloat("EndVel", declared[id]);
                fit.close();
            }
        } else {
            stock = std::make_unique<Mech3DAppearanceType>();
            stock->init(file.stem().string().c_str());
            if (!stock->mechShape[0]) return fail("missing stock shape");
            for (int id : gestures) declared[id] = stock->getEndVel(id);
        }
        auto* type = stock ? stock->mechShape[0].get() : model.get();
        shape.reset(type->CreateFrom());
        if (!shape) return false;
        if (!draw) return true;
        height = std::clamp(shape->GetMaxBox().y - shape->GetMinBox().y, 30.f, 110.f);
        char name[512]{};
        type->GetTextureName(0, name, sizeof(name));
        for (auto root : {dir / "128", dir, file.parent_path() / "128", file.parent_path()}) {
            auto path = root / name;
            auto cooked = path;
            cooked.replace_extension(".ktx2");
            if (fs::exists(cooked)) path = cooked;
            if (!stock && !fs::exists(path)) continue;
            texture = mc2::textures::load(path.generic_string().c_str(), gos_Texture_Solid, gosHint_DontShrink);
            if (texture != 0xffffffffu) break;
        }
        auto& batch = GpuMechBatcher::instance();
        if (model) batch.registerVehicleType(type);
        batch.finalizeGeometry();
        return true;
    }

    void advance() {
        prev = sim;
        mc2mechanim::MechMotion motion;
        motion.gestureId = gestures[gait];
        motion.gestureSpeed = speed;
        motion.py = (gait == 2 ? speed : -speed) * (ticks * tick);
        if (gait == 3) motion.legHeadingDeg = std::fmod(ticks * tick * 60.f, 360.f);
        mc2mechanim::TickImportedMechs(tick, ++stamp, motion, this, model.get(), true, &sim);
        ++ticks;
    }

    bool reset() {
        const int id = gestures[gait];
        speed = gait >= 3 ? 0 : requested > 0 ? requested : std::abs(declared[id]) * worldUnitsPerMeter;
        elapsed = 0;
        last = 0;
        gain = 1;
        curve = nullptr;
        if (stock) {
            stock->setAnimation(shape.get(), id);
            const float rate = std::abs(stock->getFrameRate(id));
            if (gait < 3 && (!stock->getNumFrames(id) || !rate)) return fail("missing stock gait");
            duration = rate && stock->getNumFrames(id) > 0 ? stock->getNumFrames(id) / rate : 1.f;
            clip = gait < 3 ? MechAnimationNames[id] : "Stand";
            travel = duration * (gait < 3 ? std::abs(declared[id]) * worldUnitsPerMeter : 0);
        } else {
            entry->actors.clear();
            sim = {};
            ticks = 0;
            // Let the selector settle, including its turn streak, debounce and fade.
            if (gait < 3 && speed == 0) {
                mc2clip::Phase ph;
                auto name = mc2clip::select(id, 2, 0, 0, false, false, "", ph).clip;
                if (entry->strideSpeed.contains(name)) speed = entry->strideSpeed.at(name);
            }
            for (int i = 0; i < 20; ++i) advance();
            if (sim.activeClip.empty() || (gait < 3 && !sim.locomotion)) return fail("no moving clip or speed");
            clip = sim.activeClip;
            duration = sim.durationSec;
            gain = entry->actors.at(this).strideGain;
            if (sim.locomotion && entry->distanceCurves.contains(clip))
                curve = &entry->distanceCurves.at(clip);
            travel = curve ? curve->distance.back() * entry->scale :
                entry->strideSpeed.contains(clip) ? entry->strideSpeed.at(clip) * duration : 0;
            // Start a fresh anchor history at phase zero with the settled choice.
            entry->actors.clear();
            sim.clipTimeSec = 0;
            sim.previousClip.clear();
            sim.fadeSourceLocals.clear();
            sim.prevPy = 0;
            sim.prevHeading = 0;
            ticks = 1;
        }
        cycle = duration;
        if (gait < 3) {
            if (!(speed > 0 && travel > 0)) return fail("missing stride or EndVel");
            cycle = entry && !curve ? duration / sim.playRate : travel * gain / speed;
        }
        if (!(cycle > 0 && cycle <= 60 && duration > 0 && duration <= 60)) return fail("invalid cycle");
        std::printf("%s %s %s speed=%.3f cycle_world=%.3f gain=%.3f cadence_hz=%.4f\n",
            files[current].stem().string().c_str(), names[gait], clip.c_str(), speed, travel, gain, 1 / cycle);
        return true;
    }

    // Map strip phase to game time by inverting the game's distance clock.
    float atPhase(float phase) const {
        if (!curve || !phase) return phase * cycle;
        mc2ground::PlantTrack clock;
        clock.distance = curve->distance;
        return clock.travelBetween(0, phase) * entry->scale * gain / speed;
    }

    bool sample(float t, bool raw) {
        float phase = std::fmod(t / (raw ? duration : cycle), 1.f);
        if (stock) {
            int n = stock->getNumFrames(gestures[gait]);
            if (n > 0) shape->SetFrameNum(stock->getFrameRate(gestures[gait]) < 0 ?
                n - 1.f - std::floor(phase * n) : std::floor(phase * n));
        } else if (raw) {
            auto& actor = entry->actors[shape.get()];
            if (!evaluateEntryClip(*entry, clip, phase * duration * 30, actor.lastGlobals)) return false;
            buildGpuModelDelta(*entry, actor, actor.lastGlobals);
        } else {
            const float f = t / tick;
            while (ticks <= int(f) + 1) advance();
            auto draw = sim;
            mc2::sim::presentImportedAnimation(prev, draw, f - std::floor(f));
            mc2mechanim::VisualGround flat{[](void*, const float*) { return 0.f; }, nullptr};
            mc2mechanim::CopyImportedActorPose(this, shape.get(), draw, 0, &flat);
        }
        return true;
    }
};
std::unique_ptr<Player> player;

bool report(Player& p, std::ostream& out) {
    if (!p.reset()) return false;
    auto& e = *p.entry;
    auto track = e.plants.find(p.clip);
    float low = 1e30f, high = -1e30f, drift = -1;
    glm::vec2 anchor[2]{};
    bool down[2]{};
    // Include wrap-around stances. Hip travel is peak-to-peak vertical excursion.
    for (int i = 0; i <= 120; ++i) {
        float t = p.cycle * i / 60;
        if (!p.sample(t, false)) return false;
        auto& actor = e.actors.at(p.shape.get());
        float phase = actor.clipTimeSec / p.duration;
        for (int k = 0; k < 2; ++k) {
            auto& leg = e.grounding.legs[k];
            if (size_t(leg.thigh) >= actor.lastGlobals.size() || size_t(leg.foot) >= actor.lastGlobals.size()) continue;
            float hip = actor.lastGlobals[leg.thigh].m[7] * e.scale;
            low = std::min(low, hip);
            high = std::max(high, hip);
            bool contact = track != e.plants.end() && track->second.stanceAt(phase, k) &&
                           !mc2ground::steppingAt(actor.anchors[k], phase);
            const auto& m = actor.lastGlobals[leg.foot].m;
            glm::vec2 foot = glm::vec2(m[3], m[11]) * e.scale;
            foot.y += (gait == 2 ? -1 : 1) * t * p.speed;
            if (contact && down[k]) drift = std::max(drift, glm::length(foot - anchor[k]));
            else anchor[k] = foot;
            down[k] = contact;
        }
    }
    const float stride = p.speed * p.cycle;
    out << files[current].generic_string() << '\t' << names[gait] << '\t' << p.clip << '\t'
        << p.speed << '\t' << p.duration << '\t' << p.cycle << '\t' << stride / 2 << '\t'
        << 1 / p.cycle << '\t' << p.gain << '\t';
    if (stride > 0 && drift >= 0) out << 200 * drift / stride;
    else out << "NA";
    out << '\t' << (high >= low ? std::to_string(high - low) : "NA") << '\n';
    return bool(out);
}

bool openPlayer() {
    player = std::make_unique<Player>();
    return player->load(files[current], true) && player->reset();
}
} // namespace

bool configure(Options& o, std::string& ppm) {
    if (!o.table.empty()) o.pack = o.table;
    if (o.gait.empty()) o.gait = "walk";
    gait = int(std::find(std::begin(names), std::end(names), o.gait) - names);
    if (gait >= 5 || (o.play != "game" && o.play != "authored") ||
        (o.strip && o.film) || (!o.table.empty() && o.recording())) return false;
    if (o.speed != "own") {
        char* end;
        requested = std::strtof(o.speed.c_str(), &end);
        if (*end || !std::isfinite(requested) || requested <= 0) return false;
    }
    if (o.recording() || !o.table.empty()) {
        std::error_code ec;
        fs::create_directories(o.out, ec);
        if (ec) return fail("cannot create output directory");
        if (o.recording()) ppm = (fs::path(o.out) / ("frame-" + std::to_string(SDL_GetTicksNS()) + ".ppm")).string();
    }
    return true;
}

int start(const Options& o, std::string mech) {
    opt = o;
    static mc2::gate::ScopedOverride<"MC2_MECH_IMPORT_GPU"> gpu("1");
    fs::path path(mech);
    if (o.table.empty() && (path.has_parent_path() || path.extension() == ".glb")) {
        if (opt.pack.empty()) opt.pack = path.has_parent_path() ? path.parent_path().string() : ".";
        mech = path.stem().string();
    }
    std::error_code ec;
    fs::recursive_directory_iterator it(opt.pack.empty() ? "data/tgl" : opt.pack, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        auto file = it->path();
        if (opt.pack.empty()) {
            if (file.extension() != ".ini") continue;
            FitIniFile fit;
            long feet = 0;
            if (fit.open(file.generic_string().c_str()) != NO_ERR) continue;
            if (fit.seekBlock("Nodes") == NO_ERR && fit.readIdLong("NumFeet", feet) == NO_ERR && feet == 2)
                files.push_back(file);
            fit.close();
        } else if (file.extension() == ".glb" && fs::exists(fs::path(file).replace_extension(".package.json")))
            files.push_back(file);
    }
    if (ec || files.empty()) { fail("no readable mech pack"); return 1; }
    std::sort(files.begin(), files.end());
    if (!o.table.empty()) {
        // One file per pack: its folder name (trailing separator trimmed) plus a hash of the full path, so two packs never share a table.
        std::error_code canonicalEc;
        auto packPath = fs::weakly_canonical(opt.pack, canonicalEc);
        if (packPath.filename().empty()) packPath = packPath.parent_path();
        uint64_t hash = 1469598103934665603ull;   // FNV-1a over the full path: 64 bits, and the same on every run
        for (const unsigned char c : packPath.generic_string()) hash = (hash ^ c) * 1099511628211ull;
        char packHash[24];
        std::snprintf(packHash, sizeof(packHash), "%016llx", static_cast<unsigned long long>(hash));
        const fs::path tablePath = fs::path(o.out) / ("gaits-" + packPath.filename().string() + "-" + packHash + ".tsv");
        const std::string identity = "# pack " + packPath.generic_string();
        {   // a table already there must be this pack's own: the header line is the full path, the name only a 64-bit hash of it
            std::ifstream existing(tablePath);
            std::string first;
            const bool present = fs::exists(tablePath);
            if (present && !(existing && std::getline(existing, first) && first == identity)) { fail("a table of another pack holds that name"); return 1; }
        }
        std::ofstream out(tablePath);
        out << identity << '\n';
        out << "model\tgait\tclip\tWU/s\tclip_s\tcycle_s\tstep_WU\tHz\tgain\tdrift_pct\thip_WU\n";
        bool ok = true;
        for (current = 0; current < files.size(); ++current) {
            Player p;
            if (!p.load(files[current], false)) { ok = false; continue; }
            for (gait = 0; gait < 5; ++gait) if (!report(p, out)) ok = false;
        }
        out.close();
        return ok && out ? 0 : 1;
    }
    if (mech == "auto" && opt.pack.empty()) mech = "atlas";
    if (mech != "auto") {
        while (current < files.size()) {
            auto& file = files[current];
            auto alias = file.parent_path().filename().string() + "_" + file.stem().string();
            if (!SDL_strcasecmp(file.stem().string().c_str(), mech.c_str()) ||
                !SDL_strcasecmp(alias.c_str(), mech.c_str())) break;
            ++current;
        }
    }
    if (current == files.size()) { fail("unknown mech stem"); return 1; }
    if (!openPlayer()) { stop(); return 1; }
    output = fs::path(o.out) / ((opt.pack.empty() ? std::string() : files[current].parent_path().filename().string() + "-") + files[current].stem().string() + "-" + names[gait] + "-" + opt.play);
    frames = std::max(1, int(std::ceil(60 * (o.play == "game" ? player->cycle : player->duration))));
    return 0;
}

int count() { return opt.strip ? 2 * opt.strip : frames * (opt.film ? 2 : 1); }

void grid(std::vector<uint8_t>& pixels, int& side) {
    side = 1024;
    pixels.resize(side * side * 4);
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        uint8_t c = x % 64 == 0 || y % 64 == 0 ? 210 : x % 16 == 0 || y % 16 == 0 ? 125 : 74;
        auto* p = pixels.data() + 4 * (y * side + x);
        p[0] = c; p[1] = c + 5; p[2] = c + 8; p[3] = 255;
    }
}

void key(uint32_t code) {
    if (!player) return;
    auto& p = *player;
    switch (code) {
    case SDLK_M:
        GpuMechBatcher::instance().onMapUnload();
        player.reset();
        current = (current + 1) % files.size();
        if (!openPlayer()) player.reset();
        return;
    case SDLK_C: gait = (gait + 1) % 5; break;
    case SDLK_UP: requested = p.speed + 5; break;
    case SDLK_DOWN: requested = std::max(2.f, p.speed - 5); break;
    case SDLK_O: requested = 0; break;
    case SDLK_G: opt.play = opt.play == "game" ? "authored" : "game"; break;
    case SDLK_SPACE: p.paused = !p.paused; return;
    case SDLK_PERIOD: p.paused = p.step = true; return;
    default: return;
    }
    if (!p.reset()) player.reset();
}

bool pose(int index, toy_scene::OrbitCamera& camera, float aspect) {
    if (!player) return false;
    auto& p = *player;
    const bool raw = opt.strip ? index >= opt.strip : opt.play == "authored";
    const float period = raw ? p.duration : p.cycle;
    const int i = std::max(0, index);
    float t = period * i / frames;
    if (opt.strip) {
        float phase = float(i % opt.strip) / opt.strip;
        t = raw ? phase * period : p.atPhase(phase);
    } else if (opt.show && !opt.film) {
        Uint64 now = SDL_GetTicksNS();
        if (p.step) p.elapsed += 1.f / 60;
        else if (!p.paused && p.last) p.elapsed += float(now - p.last) * 1e-9f;
        p.last = now;
        p.step = false;
        t = p.elapsed;
    }
    if (!p.sample(t, raw)) return false;
    float distance = t * (raw ? p.travel / p.duration : p.speed);
    float span = opt.follow ? 512.f : 128.f;
    float y = (gait == 2 ? 1 : -1) * (std::fmod(distance + span / 2, span) - span / 2);
    glm::vec3 pos(0, 0, y);
    auto rot = glm::angleAxis(gait == 3 ? glm::radians(60.f * t) : 0.f, glm::vec3(0, 1, 0));
    p.shape->TransformMultiShape_HierarchyOnly(&pos, &rot);
    camera.yaw = 1.57079633f;
    camera.elevation = 8;
    camera.distance = std::max(opt.follow ? 150.f : 220.f, p.height * 3.2f);   // the whole mech in frame, head to feet
    camera.target = {0, opt.follow ? y : 0, p.height * .5f};
    return true;
}

bool submit() {
    GpuMechSubmitDesc d{};
    d.mechShape = player->shape.get();
    d.mechType = player->stock.get();
    d.slot0TexHandle = player->texture;
    return GpuMechBatcher::instance().submitActor(d);
}

bool capture(int index, const std::string& ppm, Encoder encode) {
    // The present rewrites the dump every frame: wait for a new write that has stopped growing.
    static fs::file_time_type written;
    std::error_code waitEc;
    bool fresh = false;
    uintmax_t seen = 0;
    for (int tries = 0; tries < 1000; ++tries) {
        const bool here = fs::exists(ppm, waitEc);
        const auto stamp = here ? fs::last_write_time(ppm, waitEc) : written;
        const auto now = here ? fs::file_size(ppm, waitEc) : 0;
        if (stamp != written && now && now == seen) {
            written = stamp;
            fresh = true;
            break;
        }
        seen = now;
        SDL_Delay(10);
    }
    auto save = [&]() -> bool {
        if (index < 0) return true;
        if (!fresh) return fail("capture: no new dump arrived");
        if (opt.film) {
            char suffix[24];
            std::snprintf(suffix, sizeof(suffix), "-%04d.png", index);
            return encode(ppm, output.string() + suffix);
        }
        std::ifstream in(ppm, std::ios::binary);
        std::string magic;
        int w, h, maxval;
        if (!(in >> magic >> w >> h >> maxval) || magic != "P6" || maxval != 255 ||
            w <= 0 || h <= 0 || w > 16384 || h > 16384) return fail("capture: bad ppm header");
        in.get();
        const size_t width = size_t(w) * opt.strip, bytes = width * h * 6;
        if (bytes > 512u * 1024 * 1024) return fail("reduce --res or strip length");
        if (!index) sheet.resize(bytes);
        if (sheet.size() != bytes) return fail("capture: sheet size");
        // Both PPMs are bottom-up. Game above authored, phase increases to the right.
        for (int y = 0; y < h; ++y) {
            size_t row = y + (index < opt.strip ? h : 0);
            auto* dest = sheet.data() + 3 * (row * width + (index % opt.strip) * w);
            if (!in.read(reinterpret_cast<char*>(dest), 3 * w)) return fail(("capture: short read at index " + std::to_string(index)).c_str());
        }
        if (index + 1 < count()) return true;
        in.close();
        std::ofstream out(ppm, std::ios::binary);
        out << "P6\n" << width << ' ' << 2 * h << "\n255\n";
        out.write(reinterpret_cast<const char*>(sheet.data()), bytes);
        out.close();
        if (!out) return fail("capture: sheet write");
        return encode(ppm, output.string() + "-strip.png") || fail("capture: png encode");
    };
    bool saved = save();
    std::error_code ec;
    if (!saved || index + 1 >= count()) fs::remove(ppm, ec);
    return (saved && !ec) || fail("capture failed");
}

void stop() { player.reset(); }
} // namespace toy_anim
#else
namespace toy_anim {
bool configure(Options&, std::string&) { return false; }
int start(const Options&, std::string) { return 1; }
void grid(std::vector<uint8_t>&, int&) {}
void key(uint32_t) {}
bool pose(int, toy_scene::OrbitCamera&, float) { return false; }
bool submit() { return false; }
bool capture(int, const std::string&, Encoder) { return false; }
int count() { return 0; }
void stop() {}
}
#endif
