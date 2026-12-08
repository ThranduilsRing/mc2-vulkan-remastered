// mclib/mech_texname_derive.h
//
// Pure GLB/material -> MC2 texture-name derivation, extracted
// (GLB-TEXNAME-DERIVE-EXTRACT-1) from assimp_importer.cpp so the name rules are
// exercised game-free by tools/mech_texname_harness/ (no Assimp, no GL, no engine
// types). The Assimp-querying half (GetTexture, embedded "*N" resolve, glTF
// alphaMode / material-name lookup -> wantAlpha) stays in the importer; it calls
// these with the already-resolved source path + the wantAlpha decision.
//
// Catches the "asset exists but the derived atlas name is wrong" class (magenta /
// black mech) — 256-clamp off-by-one, a missed "a_" alpha-cutout prefix, a
// sanitize-rule slip — none of which a 30s tier1 smoke can see (import is gated
// off, and the failure is visual, not a crash).
//
// Firewall: header-only, <string>/<cstring> only, no engine headers.

#ifndef MC2_MECH_TEXNAME_DERIVE_H
#define MC2_MECH_TEXNAME_DERIVE_H

#include "mc2_czstring.h"
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>

namespace mech_texname {

// Package generators emit flat texture objects. Bound each lookup to its object
// so a missing ORM/tga never borrows a neighbouring material's texture name.
inline std::string_view packageObject(std::string_view text, std::string_view key) {
    const auto at = text.find(key);
    if (at == std::string_view::npos) return {};
    const auto colon = text.find(':', at + key.size());
    if (colon == std::string_view::npos) return {};
    const auto begin = text.find_first_not_of(" \t\r\n", colon + 1);
    if (begin == std::string_view::npos || text[begin] != '{') return {};
    int depth = 0;
    bool quoted = false;
    for (auto i = begin; i < text.size(); ++i) {
        switch (text[i]) {
        case '\\': if (quoted) { ++i; continue; } break;
        case '"': quoted = !quoted; break;
        default: break;
        }
        if (quoted) continue;
        if (text[i] == '{') ++depth;
        if (text[i] == '}' && --depth == 0) return text.substr(begin, i - begin + 1);
    }
    return {};
}
inline std::string importedOrmName(std::string_view package) {
    const auto orm = packageObject(packageObject(package, "\"materials\""), "\"orm\"");
    const auto key = orm.find("\"tga\"");
    if (key == std::string_view::npos) return {};
    const auto colon = orm.find(':', key + 5);
    if (colon == std::string_view::npos) return {};
    const auto begin = orm.find_first_not_of(" \t\r\n", colon + 1);
    if (begin == std::string_view::npos || orm[begin] != '"') return {};
    const auto end = orm.find('"', begin + 1);
    if (end == std::string_view::npos) return {};
    return std::string(orm.substr(begin + 1, end - begin - 1));
}
inline bool useOrm(bool stockOrm, bool importedLoaded, bool importedOrmDeclared) {
    return stockOrm || (importedLoaded && importedOrmDeclared);
}

// Strip directory to the basename (last '/' or '\\'). Replica of StripPath.
inline std::string stripPath(std::string_view p) {
    const size_t s1 = p.rfind('/');
    const size_t s2 = p.rfind('\\');
    size_t pos;
    if (s1 == std::string::npos) pos = s2;
    else if (s2 == std::string::npos) pos = s1;
    else pos = (s1 > s2) ? s1 : s2;
    return std::string((pos == std::string::npos) ? p : p.substr(pos + 1));
}

// Damage/destruction/UI parts dropped from the intact bind-pose import. Replica
// of skelMeshDropped.
inline bool isDroppedMeshName(mc2::czstring n) {
    if (!n) return false;
    std::string s = n;
    for (char& c : s) c = static_cast<char>(((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c));
    return s.find("_explode") != std::string::npos || s.find("_dmg") != std::string::npos
        || s.find("blip") != std::string::npos || s.find("indc") != std::string::npos
        || s.find("uix") != std::string::npos;
}

// Derive the MC2 texture name from an already-resolved source image path and the
// alpha-cutout decision: strip dir+ext, sanitize to [a-z0-9_-] (else '_'),
// lowercase, clamp so stem+".tga"+NUL fits textureName[256], append ".tga", and
// (if wantAlpha) prefix "a_" (re-clamped). Returns "" if the sanitized stem is
// empty (caller treats as no-texture). Byte-identical to the original tail.
inline std::string deriveName(std::string_view src, bool wantAlpha) {
    std::string stem = stripPath(src);
    const size_t dot = stem.find_last_of('.');
    if (dot != std::string::npos) stem.erase(dot);

    for (auto & stemElem : stem) {
        char c = stemElem;
        if (c >= 'A' && c <= 'Z') c = static_cast<char>((c - 'A' + 'a'));
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                      || c == '_' || c == '-';
        stemElem = ok ? c : '_';
    }
    if (stem.empty()) return std::string();

    const size_t kMaxName = 256;
    const size_t kExt = 4;  // ".tga"
    if (stem.size() + kExt + 1 > kMaxName) stem.erase(kMaxName - kExt - 1);

    stem += ".tga";

    if (wantAlpha && stem.compare(0, 2, "a_") != 0) {
        if (stem.size() + 2 + 1 > 256) stem.erase(256 - 2 - 1);
        stem.insert(0, "a_");
    }
    return stem;
}

// glTF baseColorFactor for a material with NO base-colour texture. The mech and prop draw paths take colour only from a
// texture, so such a material is named "_basecolor_RRGGBBAA.tga": texture_assets.cpp::load() synthesises a 1x1 texture of
// that colour (no file). The factor is linear in glTF; the texture is sampled as sRGB, so the bytes are sRGB-encoded.
// A white (1,1,1,1) factor returns "" so the material keeps its stock "NULLTXM" and stock pixels never change.
inline unsigned char linearToSrgb8(float v) {
    if (!(v > 0.0f)) return 0;
    if (v >= 1.0f) return 255;
    const float s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    const float c = s * 255.0f + 0.5f;
    return static_cast<unsigned char>(c >= 255.0f ? 255 : c);
}
inline std::string solidColourName(float r, float g, float b, float a) {
    const unsigned char c[4] = {linearToSrgb8(r), linearToSrgb8(g), linearToSrgb8(b),
                                static_cast<unsigned char>(a >= 1.0f ? 255 : a <= 0.0f ? 0 : static_cast<int>(a * 255.0f + 0.5f))};
    if (c[0] == 255 && c[1] == 255 && c[2] == 255 && c[3] == 255) return std::string();
    static const char hex[] = "0123456789abcdef";
    std::string out = "_basecolor_";
    for (unsigned char v : c) { out += hex[v >> 4]; out += hex[v & 15]; }
    return out + ".tga";
}
// True (and the RGBA bytes) when the path's basename is a synthetic solid-colour name.
inline bool parseSolidColourName(std::string_view path, unsigned char rgba[4]) {
    const size_t slash = path.find_last_of("/\\");
    const std::string_view base = slash == std::string_view::npos ? path : path.substr(slash + 1);
    constexpr std::string_view prefix = "_basecolor_";
    if (base.size() < prefix.size() + 8 || base.compare(0, prefix.size(), prefix) != 0) return false;
    for (int i = 0; i < 4; ++i) {
        int v = 0;
        for (int k = 0; k < 2; ++k) {
            const char ch = base[prefix.size() + i * 2 + k];
            int d;
            if (ch >= '0' && ch <= '9') d = ch - '0';
            else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10;
            else return false;
            v = v * 16 + d;
        }
        rgba[i] = static_cast<unsigned char>(v);
    }
    return true;
}
inline bool isSolidColourName(std::string_view path) { unsigned char c[4]; return parseSolidColourName(path, c); }

}  // namespace mech_texname

#endif  // MC2_MECH_TEXNAME_DERIVE_H
