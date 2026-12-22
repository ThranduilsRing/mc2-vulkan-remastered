// UI-CHROME-SPLIT-1: see ui_chrome_sheets.h.
#include "ui_chrome_sheets.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <ranges>
#include <set>
#include <span>

namespace mc2::ui_chrome {

namespace {
constexpr char kSlash = 0x2f;
constexpr char kBackslash = 0x5c;
}  // namespace

std::optional<std::reference_wrapper<const Sheet>> Manifest::find(std::string_view key) const {
    for (const auto& [name, sheet] : sheets)
        if (name == key) return std::cref(sheet);
    return std::nullopt;
}

bool parseManifest(std::string_view json, Manifest& out, std::string* err) {
    std::string context = "version";
    auto fail = [&](std::string_view why) {
        if (err) *err = "data/art/ui/manifest.json: " + context + ": " + std::string(why);
        out.sheets.clear();
        return false;
    };
    // JSON's get<int>() also accepts floats and narrows large integers. Neither is a layout dimension.
    auto integer = [](const nlohmann::json& value) {
        if (!value.is_number_integer()) throw std::runtime_error("expected integer");
        if (value.is_number_unsigned()) {
            if (value.get<uint64_t>() > static_cast<uint64_t>(std::numeric_limits<int>::max()))
                throw std::runtime_error("integer out of range");
        } else {
            const auto n = value.get<int64_t>();
            if (n < std::numeric_limits<int>::min() || n > std::numeric_limits<int>::max())
                throw std::runtime_error("integer out of range");
        }
        return value.get<int>();
    };
    try {
        nlohmann::json j = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
        if (j.is_discarded() || !j.is_object()) return fail("not a JSON object");
        if (!j.contains("version") || integer(j["version"]) != 1) return fail("unsupported manifest version");
        context = "sheets";
        const auto sheetsIt = j.find("sheets");
        if (sheetsIt == j.end() || !sheetsIt->is_object()) return fail("expected object");
        out.sheets.clear();
        for (auto it = sheetsIt->begin(); it != sheetsIt->end(); ++it) {
            const auto& js = it.value();
            const std::string sheetContext = "sheet " + it.key();
            context = sheetContext + " size";
            if (!js.is_object() || !js.contains("size") || !js["size"].is_array() || js["size"].size() != 2)
                return fail("expected pair");
            Sheet s;
            s.key = it.key();
            s.w = integer(js["size"][0]);
            s.h = integer(js["size"][1]);
            if (s.w <= 0 || s.h <= 0 || s.w > 8192 || s.h > 8192) return fail("bad dimensions");
            context = sheetContext + " mode";
            const auto mode = js.value("mode", std::string("RGB"));
            if (mode != "RGB" && mode != "RGBA") return fail("expected RGB or RGBA");
            s.rgba = mode == "RGBA";
            context = sheetContext + " pad";
            s.pad = js.contains("pad") ? integer(js["pad"]) : 0;
            if (s.pad < 0 || s.pad > 16) return fail("bad pad");
            context = sheetContext + " scale";
            s.scale = js.contains("scale") ? integer(js["scale"]) : 1;
            if (s.scale < 1 || s.scale > 8) return fail("bad scale");
            context = sheetContext + " hires";
            s.hires = js.contains("hires") ? integer(js["hires"]) : 1;
            if (s.hires < 1 || s.hires > 8) return fail("bad hires");
            context = sheetContext + " scaled size";
            const int largestScale = std::max(s.scale, s.hires);
            if (s.w > 16384 / largestScale || s.h > 16384 / largestScale)
                return fail("exceeds 16384 pixels per side");
            std::set<std::string> names;
            context = sheetContext + " widgets";
            if (js.contains("widgets")) {
                if (!js["widgets"].is_object()) return fail("expected object");
                for (auto wi = js["widgets"].begin(); wi != js["widgets"].end(); ++wi) {
                    const auto& jw = wi.value();
                    context = sheetContext + " widget " + wi.key() + " rect";
                    if (!jw.is_object() || !jw.contains("rect") || !jw["rect"].is_array() || jw["rect"].size() != 4)
                        return fail("expected four integers");
                    Widget w;
                    w.name = wi.key();
                    w.x = integer(jw["rect"][0]);
                    w.y = integer(jw["rect"][1]);
                    w.w = integer(jw["rect"][2]);
                    w.h = integer(jw["rect"][3]);
                    if (w.x < 0 || w.y < 0 || w.w <= 0 || w.h <= 0 || w.x > s.w || w.y > s.h || w.w > s.w - w.x || w.h > s.h - w.y)
                        return fail("rect outside sheet");
                    const auto [namePos, fresh] = names.insert(w.name);
                    if (std::ranges::any_of(w.name, [](char c) { return c == kSlash || c == kBackslash; }) || !fresh)
                        return fail("bad or duplicate name");
                    if (jw.contains("nine")) {
                        context = sheetContext + " widget " + wi.key() + " nine";
                        if (!jw["nine"].is_array() || jw["nine"].size() != 4) return fail("expected four integers");
                        for (size_t i = 0; i < 4; ++i) w.nine[i] = integer(jw["nine"][i]);
                        w.hasNine = w.nine[0] >= 0 && w.nine[1] >= 0 && w.nine[2] >= 0 && w.nine[3] >= 0 &&
                                    w.nine[0] < w.w && w.nine[2] < w.w - w.nine[0] &&
                                    w.nine[1] < w.h && w.nine[3] < w.h - w.nine[1];
                        if (!w.hasNine) return fail("borders outside rect");
                    }
                    s.widgets.push_back(std::move(w));
                }
            }
            out.sheets.emplace(s.key, std::move(s));
        }
        if (err) err->clear();
        return true;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

std::string manifestToJson(const Manifest& m) {
    nlohmann::json j;
    j["version"] = 1;
    nlohmann::json sheets = nlohmann::json::object();
    for (const auto& [key, s] : m.sheets) {
        nlohmann::json js;
        js["size"] = {s.w, s.h};
        js["mode"] = s.rgba ? "RGBA" : "RGB";
        if (s.pad) js["pad"] = s.pad;
        if (s.scale != 1) js["scale"] = s.scale;
        if (s.hires != 1) js["hires"] = s.hires;
        nlohmann::json ws = nlohmann::json::object();
        for (const auto& w : s.widgets) {
            nlohmann::json jw;
            jw["rect"] = {w.x, w.y, w.w, w.h};
            if (w.hasNine) jw["nine"] = {w.nine[0], w.nine[1], w.nine[2], w.nine[3]};
            ws[w.name] = std::move(jw);
        }
        js["widgets"] = std::move(ws);
        sheets[key] = std::move(js);
    }
    j["sheets"] = std::move(sheets);
    return j.dump();
}

namespace {
// MENU-FRAME-1: the authored menu pieces carry a ~1 stock texel light-blue outline: the original sprites were anti-aliased against a
// blue-grey backdrop and keyed, so the edge texels are opaque blue instead of paint. Over the dark starfield it reads as a haze
// around every frame piece and hazard block. Texels within `band` of the silhouette (alpha < 128) that are bluer than the
// nearest interior texel take that interior texel's colour. Colour only; alpha and the silhouette are untouched.
void repaintBlueRim(std::vector<uint8_t>& rgba, int w, int h, int k, const std::vector<bool>& keep) {
    const size_t n = static_cast<size_t>(w) * h;
    const int band = std::max(2, k * 5 / 2);
    constexpr uint8_t kUnset = 0xff;
    std::vector<uint8_t> dist(n, kUnset);
    std::vector<size_t> queue;
    for (size_t i = 0; i < n; ++i)
        if (rgba[i * 4 + 3] < 128) { dist[i] = 0; queue.push_back(i); }
    const auto forNeighbours = [&](size_t i, auto&& fn) {
        const size_t x = i % static_cast<size_t>(w), y = i / static_cast<size_t>(w);
        if (x > 0) fn(i - 1);
        if (x + 1 < static_cast<size_t>(w)) fn(i + 1);
        if (y > 0) fn(i - w);
        if (y + 1 < static_cast<size_t>(h)) fn(i + w);
    };
    for (size_t at = 0; at < queue.size(); ++at) {
        const size_t i = queue[at];
        if (dist[i] >= band + 1) continue;
        forNeighbours(i, [&](size_t j) { if (dist[j] == kUnset) { dist[j] = static_cast<uint8_t>(dist[i] + 1); queue.push_back(j); } });
    }
    // Nearest interior texel (distance > band) for each band texel, flooded outwards.
    std::vector<size_t> from(n, SIZE_MAX);
    queue.clear();
    for (size_t i = 0; i < n; ++i) {
        if (rgba[i * 4 + 3] < 128 || dist[i] <= band) continue;
        bool touchesBand = false;
        forNeighbours(i, [&](size_t j) { touchesBand = touchesBand || (dist[j] != kUnset && dist[j] <= band && dist[j] > 0); });
        if (!touchesBand) continue;
        from[i] = i;
        queue.push_back(i);
    }
    for (size_t at = 0; at < queue.size(); ++at) {
        const size_t i = queue[at];
        forNeighbours(i, [&](size_t j) {
            if (from[j] == SIZE_MAX && dist[j] != kUnset && dist[j] > 0 && dist[j] <= band) { from[j] = from[i]; queue.push_back(j); }
        });
    }
    const auto bluish = [&](size_t i) { return static_cast<int>(rgba[i * 4 + 2]) - static_cast<int>(rgba[i * 4]); };
    for (size_t i = 0; i < n; ++i) {
        if (keep[i] || from[i] == SIZE_MAX || from[i] == i || dist[i] == 0 || dist[i] > band) continue;
        if (bluish(i) <= bluish(from[i]) + 24) continue;
        std::copy_n(rgba.data() + from[i] * 4, 3, rgba.data() + i * 4);
    }
}
}  // namespace

// Stock menu mattes are baked black; text wells are separate filled widgets.
bool clearMenuMatte(std::string_view path, Pixels& px) {
    std::string key(path.substr(path.find_last_of("/\\") + 1));
    for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto dot = key.find_last_of('.');
    if (dot != std::string::npos) key.resize(dot);
    const bool menu = key == "mcl_mm_1" || key == "mcl_mm_2" || key == "mcl_mm_3" ||
                      key == "mcl_mm_5" || key == "mcl_mm_12";
    const bool dialog = key.starts_with("mcl_dialog_");
    const bool frame = key == "mcl_splashscreen_frame_1" || key == "mcl_splashscreen_frame_2";
    const bool saveList = key.size() == 8 && key.starts_with("mcl_sm_") && key[7] >= '1' && key[7] <= '4';
    if ((!menu && !dialog && !frame && !saveList) || px.w <= 0 || px.h <= 0 || (px.channels != 3 && px.channels != 4)) return false;
    std::vector<uint8_t> rgba(static_cast<size_t>(px.w) * px.h * 4);
    // The coordinates below are authored in the 1x 256-texel sheet; a 4x (or any whole multiple) sheet scales them by k.
    const int k = px.w >= 256 && px.w % 256 == 0 ? px.w / 256 : 1;
    // A remastered (4x) widget set carries the source art's own alpha. Texels it marks solid (alpha >= kSolidAlpha) are
    // opaque chrome whatever their colour: black hazard stripes and vents must not be keyed out as "matte". Plate and well
    // areas are authored translucent (alpha ~0.85), so the value key still opens them.
    constexpr int kSolidAlpha = 250;
    const bool hiresMenu = menu && k > 1 && px.channels == 4;
    const bool hiresAlpha = (key == "mcl_mm_1" || key == "mcl_mm_3" || key == "mcl_mm_12") && k > 1 && px.channels == 4;
    // Open the title and outer-frame mattes; retain the hazard stripes' black paint.
    const auto isOpening = [&](int X, int Y) {
        return dialog || frame || key == "mcl_mm_5" || key == "mcl_mm_12" ||
            (key == "mcl_mm_1" && ((X >= 125 && Y < 100) || (X >= 130 && Y >= 112 && Y < 181) ||
                                      (X >= 124 && X < 144 && Y >= 214))) ||
            (key == "mcl_mm_2" && (Y < 94 || (Y >= 116 && Y < 210))) ||
            (key == "mcl_mm_3" && ((X < 114 && Y < 200) || (X < 57 && X + Y < 255) ||
                                       (X >= 57 && X < 114 && Y < 232 && X + 110 > Y) ||
                                       (X >= 171 && Y < 178)));
    };
    // Only the sheets that hold hazard blocks (mm_1, mm_3; mm_2 is the plate and its dark lip) are protected, and only outside the value-keyed openings: inside an opening the plate
    // and void texels are meant to open, whatever their authored alpha.
    const auto solidAt = [&](size_t i) {
        return hiresAlpha && px.data[i * 4 + 3] >= kSolidAlpha &&
               !isOpening(static_cast<int>(i % px.w) / k, static_cast<int>(i / px.w) / k);
    };
    for (int y = 0; y < px.h; ++y) for (int x = 0; x < px.w; ++x) {
        const int X = x / k, Y = y / k;
        const size_t i = static_cast<size_t>(y) * px.w + x, src = i * px.channels, dst = i * 4;
        std::copy_n(px.data.data() + src, 3, rgba.data() + dst);
        // The three stock button rows include opaque black wells and white
        // brackets. Their FIT animation supplies the tint; keep the source paint.
        if (key == "mcl_mm_12" && Y < 96) {
            rgba[dst + 3] = px.channels == 4 ? px.data[src + 3] : 255;
            continue;
        }
        const int value = std::max({rgba[dst], rgba[dst + 1], rgba[dst + 2]});
        if (menu || frame) {
            auto paint = (static_cast<uint32_t>(rgba[dst]) << 16) |
                         (static_cast<uint32_t>(rgba[dst + 1]) << 8) | rgba[dst + 2];
            if (key == "mcl_mm_12") paint = menuTintCarrier(paint);
            const bool title = (key == "mcl_mm_1" && X >= 125 && Y < 100) ||
                               (key == "mcl_mm_2" && (Y < 94 || (Y >= 116 && Y < 210)));
            if (!title) paint = menuYellow(paint); // Only the logo retains its authored gold gradient.
            rgba[dst] = static_cast<uint8_t>(paint >> 16);
            rgba[dst + 1] = static_cast<uint8_t>(paint >> 8);
            rgba[dst + 2] = static_cast<uint8_t>(paint);
        }
        // Retain the dialog button wells; the surrounding cable voids remain open.
        const bool well = dialog && ((key.ends_with("_3") && X >= 50 && X < 178 && Y >= 118 && Y < 236) ||
                                     (key == "mcl_dialog_onebutton_4" && X < 99 && Y < 118));
        const bool opening = isOpening(X, Y);
        const int coverage = well || !opening ? 255 : std::clamp((value - 4) * 255 / 12, 0, 255);
        rgba[dst + 3] = static_cast<uint8_t>((px.channels == 4 ? px.data[src + 3] : 255) * coverage / 255);
    }
    // Only exterior-connected matte is empty space. Enclosed black paint (hazard
    // stripes, vents and button wells) belongs to the chrome.
    std::vector<bool> exterior(static_cast<size_t>(px.w) * px.h, false);
    std::vector<size_t> pending;
    const auto visit = [&](size_t i) {
        const int authored = px.channels == 4 ? px.data[i * 4 + 3] : 255;
        if (!exterior[i] && (rgba[i * 4 + 3] < authored || authored == 0)) {
            exterior[i] = true;
            pending.push_back(i);
        }
    };
    for (int x = 0; x < px.w; ++x) { visit(x); visit(static_cast<size_t>(px.h - 1) * px.w + x); }
    for (int y = 0; y < px.h; ++y) { visit(static_cast<size_t>(y) * px.w); visit(static_cast<size_t>(y + 1) * px.w - 1); }
    for (size_t at = 0; at < pending.size(); ++at) {
        const size_t i = pending[at];
        if (i % px.w) visit(i - 1);
        if (i % px.w + 1 < static_cast<size_t>(px.w)) visit(i + 1);
        if (i >= static_cast<size_t>(px.w)) visit(i - px.w);
        if (i + px.w < exterior.size()) visit(i + px.w);
    }
    for (size_t i = 0; i < exterior.size(); ++i)
        if (dialog && !exterior[i]) rgba[i * 4 + 3] = px.channels == 4 ? px.data[i * 4 + 3] : 255;
    if (!dialog && !frame) {
        // Pure-black matte (value < 4) connected to the sheet edge is empty space, including the
        // hazard-stripe and frame pieces the openings above leave opaque; stripe paint is 4+ and stays.
        // Dark pixels (< 16) within two pixels of that matte ramp out so no black fringe is left.
        const size_t w = static_cast<size_t>(px.w), h = static_cast<size_t>(px.h);
        const auto srcValue = [&](size_t i) { return std::max({px.data[i * px.channels], px.data[i * px.channels + 1], px.data[i * px.channels + 2]}); };
        const auto skip = [&](size_t i) { return key == "mcl_mm_12" && i / w < static_cast<size_t>(96 * k); };
        std::vector<bool> clear(w * h, false);
        pending.clear();
        const auto seed = [&](size_t i) {
            if (!clear[i] && !skip(i) && !solidAt(i) && (srcValue(i) < 4 || rgba[i * 4 + 3] == 0)) { clear[i] = true; pending.push_back(i); }
        };
        for (size_t x = 0; x < w; ++x) { seed(x); seed((h - 1) * w + x); }
        for (size_t y = 0; y < h; ++y) { seed(y * w); seed(y * w + w - 1); }
        for (size_t at = 0; at < pending.size(); ++at) {
            const size_t i = pending[at];
            if (i % w) seed(i - 1);
            if (i % w + 1 < w) seed(i + 1);
            if (i >= w) seed(i - w);
            if (i + w < clear.size()) seed(i + w);
        }
        std::vector<bool> grown = clear;
        for (size_t i = 0; i < clear.size(); ++i) if (clear[i]) rgba[i * 4 + 3] = 0;
        for (int pass = 0; pass < 2 * k; ++pass) {
            std::vector<bool> next = grown;
            for (size_t y = 0; y < h; ++y) for (size_t x = 0; x < w; ++x) {
                const size_t i = y * w + x;
                if (grown[i] || skip(i) || solidAt(i) || srcValue(i) >= 16) continue;
                bool touches = false;
                for (int dy = -1; dy <= 1 && !touches; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    const long nx = static_cast<long>(x) + dx, ny = static_cast<long>(y) + dy;
                    const long j = static_cast<long>(i) + dy * static_cast<long>(w) + dx;
                    if (nx >= 0 && ny >= 0 && nx < static_cast<long>(w) && ny < static_cast<long>(h) && grown[static_cast<size_t>(j)]) { touches = true; break; }
                }
                if (!touches) continue;
                next[i] = true;
                const int ramp = std::clamp((srcValue(i) - 4) * 255 / 12, 0, 255);
                rgba[i * 4 + 3] = static_cast<uint8_t>(std::min<int>(rgba[i * 4 + 3], ramp));
            }
            grown = std::move(next);
        }
    }
    if (hiresMenu) {
        // The widget PNGs hold the colour premultiplied over black; the draw blends straight alpha, so undo it on the
        // translucent silhouette edge (else a dark fringe rings every piece).
        for (size_t i = 0; i < rgba.size() / 4; ++i) {
            const int a = px.data[i * 4 + 3];
            if (a == 0 || a >= kSolidAlpha || rgba[i * 4 + 3] == 0) continue;
            for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = static_cast<uint8_t>(std::min(255, rgba[i * 4 + c] * 255 / a));
        }
    }
    if (menu || frame) {
        // The logo and the button rows keep their authored edges.
        std::vector<bool> keep(static_cast<size_t>(px.w) * px.h, false);
        for (int y = 0; y < px.h; ++y) for (int x = 0; x < px.w; ++x) {
            const int X = x / k, Y = y / k;
            keep[static_cast<size_t>(y) * px.w + x] = (key == "mcl_mm_1" && X >= 125 && Y < 100) ||
                (key == "mcl_mm_2" && (Y < 94 || (Y >= 116 && Y < 210))) || (key == "mcl_mm_12" && Y < 96);
        }
        repaintBlueRim(rgba, px.w, px.h, k, keep);
    }
    px.channels = 4;
    px.data = std::move(rgba);
    return true;
}

bool composeSheet(const Sheet& sheet, const WidgetLoader& load, Pixels& out, std::string* err) {
    auto fail = [&](std::string_view why) {
        if (err) *err = std::string(why);
        out = Pixels{};
        return false;
    };
    if (sheet.widgets.empty()) return fail("sheet " + sheet.key + " has no widgets");
    const int ch = sheet.rgba ? 4 : 3;
    const int k = sheet.scale < 1 ? 1 : sheet.scale;
    const int outW = sheet.w * k;
    out.w = outW;
    out.h = sheet.h * k;
    out.channels = ch;
    out.data.assign(static_cast<size_t>(out.w) * out.h * ch, 0);
    if (!sheet.rgba)   // the authored RGB sheets key transparency on FF00FF; uncovered texels stay "no art"
        for (size_t i = 0; i < out.data.size(); i += 3) { out.data[i] = 255; out.data[i + 2] = 255; }
    Pixels px;
    for (const auto& w : sheet.widgets) {
        px = Pixels{};
        const PaddedRect pr = paddedRect(sheet, w);
        const int pw = (pr.x1 - pr.x0) * k, ph = (pr.y1 - pr.y0) * k;
        if (!load(sheet, w, px) || px.w != pw || px.h != ph || px.data.size() != static_cast<size_t>(px.w) * px.h * px.channels ||
            (px.channels != 3 && px.channels != 4))
            return fail("widget " + sheet.key + ": " + w.name + " missing or wrong size");
        // The padded ring holds the authored neighbours, so it agrees with any widget whose core it overlaps.
        for (int y = 0; y < ph; ++y) {
            uint8_t* dst = out.data.data() + (static_cast<size_t>(pr.y0) * k + y) * outW * ch + static_cast<size_t>(pr.x0) * k * ch;
            const uint8_t* src = px.data.data() + static_cast<size_t>(y) * pw * px.channels;
            for (int x = 0; x < pw; ++x) {
                dst[x * ch + 0] = src[x * px.channels + 0];
                dst[x * ch + 1] = src[x * px.channels + 1];
                dst[x * ch + 2] = src[x * px.channels + 2];
                if (ch == 4) dst[x * ch + 3] = px.channels == 4 ? src[x * 4 + 3] : 255;
            }
        }
    }
    return true;
}

namespace {
uint32_t crc32Of(std::span<const uint8_t> p) {
    // Compile-time table: no lazy init, so concurrent callers share only read-only data.
    static constexpr std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xffffffffu;
    for (const uint8_t b : p) crc = table[(crc ^ b) & 0xff] ^ (crc >> 8);
    return ~crc;
}
void be32(std::vector<uint8_t>& v, uint32_t x) {
    for (const int shift : {24, 16, 8, 0}) v.push_back(static_cast<uint8_t>(x >> shift));
}
void chunk(std::vector<uint8_t>& png, std::string_view type, const std::vector<uint8_t>& body) {
    be32(png, static_cast<uint32_t>(body.size()));
    std::vector<uint8_t> tb(type.begin(), type.end());
    tb.insert(tb.end(), body.begin(), body.end());
    png.insert(png.end(), tb.begin(), tb.end());
    be32(png, crc32Of(tb));
}
}  // namespace

std::vector<uint8_t> encodePngStored(const Pixels& px) {
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (px.w <= 0 || px.h <= 0 || (px.channels != 3 && px.channels != 4) ||
        px.data.size() != static_cast<size_t>(px.w) * px.h * px.channels)
        return {};
    std::vector<uint8_t> ihdr;
    be32(ihdr, static_cast<uint32_t>(px.w));
    be32(ihdr, static_cast<uint32_t>(px.h));
    ihdr.insert(ihdr.end(), {8, static_cast<uint8_t>(px.channels == 4 ? 6 : 2), 0, 0, 0});
    chunk(png, "IHDR", ihdr);
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(px.h) * (static_cast<size_t>(px.w) * px.channels + 1));
    for (int y = 0; y < px.h; ++y) {
        raw.push_back(0);   // filter: none
        const uint8_t* row = px.data.data() + static_cast<size_t>(y) * px.w * px.channels;
        raw.insert(raw.end(), row, row + static_cast<size_t>(px.w) * px.channels);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    size_t pos = 0;
    do {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        z.push_back(last ? 1 : 0);
        const auto len = static_cast<uint16_t>(n);
        const auto nlen = static_cast<uint16_t>(~len);
        z.push_back(static_cast<uint8_t>(len)); z.push_back(static_cast<uint8_t>(len >> 8));
        z.push_back(static_cast<uint8_t>(nlen)); z.push_back(static_cast<uint8_t>(nlen >> 8));
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    } while (pos < raw.size());
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    be32(z, (b << 16) | a);
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    return png;
}

std::string sheetKeyFromPath(std::string_view path) {
    std::string p(path);
    for (char& c : p) c = c == kBackslash ? kSlash : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char kDir[] = "data/art/gui/";
    const auto at = p.find(kDir);
    if (at == std::string::npos) return {};
    std::string name = p.substr(at + sizeof(kDir) - 1);
    if (name.empty() || name.find('/') != std::string::npos) return {};
    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos) name.resize(dot);
    return name;
}

bool nineSliceQuads(int srcW, int srcH, const std::array<int, 4>& in, float dx, float dy, float dw, float dh,
                    std::array<Quad, 9>& out, float cornerScaleX, float cornerScaleY) {
    const int l = in[0], t = in[1], r = in[2], b = in[3];
    if (l < 0 || t < 0 || r < 0 || b < 0 || l + r >= srcW || t + b >= srcH) return false;
    if (cornerScaleX <= 0.f || cornerScaleY <= 0.f) return false;
    if (dw < static_cast<float>(l + r) * cornerScaleX || dh < static_cast<float>(t + b) * cornerScaleY) return false;
    const auto f = [](int v) { return static_cast<float>(v); };
    const float sx[4] = {0.f, f(l), f(srcW - r), f(srcW)};
    const float sy[4] = {0.f, f(t), f(srcH - b), f(srcH)};
    const float ox[4] = {dx, dx + f(l) * cornerScaleX, dx + dw - f(r) * cornerScaleX, dx + dw};
    const float oy[4] = {dy, dy + f(t) * cornerScaleY, dy + dh - f(b) * cornerScaleY, dy + dh};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            out[row * 3 + col] = {ox[col], oy[row], ox[col + 1], oy[row + 1], sx[col], sy[row], sx[col + 1], sy[row + 1]};
    return true;
}

}  // namespace mc2::ui_chrome
