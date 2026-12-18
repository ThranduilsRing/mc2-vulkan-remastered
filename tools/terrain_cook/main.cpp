#include "terrain_surface_cook.h"
#include "terrain_gi.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
std::vector<uint8_t> read(const char* path, size_t expected) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() != std::streamoff(expected)) throw std::runtime_error("input size mismatch");
    std::vector<uint8_t> bytes(expected);
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(expected))) throw std::runtime_error("input read failed");
    return bytes;
}
uint32_t side(const char* text) {
    size_t end = 0;
    const auto n = std::stoul(text, &end);
    if (text[end] || n == 0 || n > mc2terrain::SurfaceCookInput::kMaxSourceSide) throw std::runtime_error("invalid image side");
    return static_cast<uint32_t>(n);
}
float scalar(const char* text) {
    size_t end = 0;
    const auto n = std::stof(text, &end);
    if (text[end]) throw std::runtime_error("invalid scalar");
    return n;
}
}

int main(int argc, char** argv) {
    if (argc < 6) {
        std::cerr << "terrain_cook source.rgba width height world_span output.tsf [--srgb] [--origin x y] "
                     "[--shore grid.f32 width height water] [--shore-bounds x y width height] [--breakup]\n"
                     "GI mode: terrain_cook atlas.rgba width height atlas_span lighting.mc2gi --origin x y "
                     "--gi heights.f32 vertices [resolution rays]\n";
        return 2;
    }
    try {
        mc2terrain::SurfaceCookInput in;
        in.colorWidth = side(argv[2]); in.colorHeight = side(argv[3]);
        in.worldSpan = scalar(argv[4]); in.topLeftY = in.worldSpan;
        in.outputWidth = std::min(in.colorWidth * 2, mc2terrain::SurfaceAsset::kMaxSide);
        in.outputHeight = std::min(in.colorHeight * 2, mc2terrain::SurfaceAsset::kMaxSide);
        // Cook/pack handoff: write lighting.mc2gi beside gameplay_height.sig in
        // <mission>.beauty before pack_assets groups that directory as one unit.
        // Input is the decoded RGBA8 atlas and row-major gameplay vertex heights.
        if (argc >= 10 && std::string(argv[6]) == "--origin" && std::string(argv[9]) == "--gi") {
            if (argc != 12 && argc != 14) throw std::runtime_error("expected grid, vertices and optional resolution rays");
            const auto n = side(argv[11]);
            if (n < 2 || n > 4096) throw std::runtime_error("invalid vertex count");
            auto raw = read(argv[10], size_t(n)*n*sizeof(float));
            std::vector<float> grid(size_t(n)*n);
            std::memcpy(grid.data(), raw.data(), raw.size());
            auto rgba = read(argv[1], size_t(in.colorWidth)*in.colorHeight*4);
            mc2terrain::gi::Source src{grid, n, n*64.f, rgba, in.colorWidth, in.colorHeight,
                                       scalar(argv[7]), scalar(argv[8]), in.worldSpan};
            auto bytes = mc2terrain::gi::bake(src, argc == 14 ? side(argv[12]) : 1024,
                                              argc == 14 ? side(argv[13]) : 32);
            std::ofstream out(argv[5], std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            out.close();
            if (!out) throw std::runtime_error("GI write failed");
            return 0;
        }
        // Probe-grid sidecar (LIGHTING-22 s3): offline only, written to a scratch dir, never an install or pak.
        if (argc >= 14 && std::string(argv[6]) == "--origin" && std::string(argv[9]) == "--gi-probes") {
            if (argc != 14 && argc != 18) throw std::runtime_error("expected grid, vertices, outdir, stem and optional nx ny nz rays");
            const auto n = side(argv[11]);
            if (n < 2 || n > 4096) throw std::runtime_error("invalid vertex count");
            const std::filesystem::path dir(argv[12]);
            std::string lowered = dir.generic_string();
            std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (lowered.find("mc2-opengl") != std::string::npos || lowered.find(".pak") != std::string::npos)
                throw std::runtime_error("refusing to write a sidecar into an install or pak");
            const std::string stem(argv[13]);
            if (stem.empty() || stem.find_first_of("/\\:") != std::string::npos) throw std::runtime_error("invalid stem");
            const uint32_t nx = argc == 18 ? side(argv[14]) : 64, ny = argc == 18 ? side(argv[15]) : 64,
                           nz = argc == 18 ? side(argv[16]) : 3, rays = argc == 18 ? side(argv[17]) : 32;
            if (nx < 2 || ny < 2 || uint64_t(nx) * ny * nz > mc2terrain::gi::kMaxProbes) throw std::runtime_error("invalid probe lattice");
            const auto t0 = std::chrono::steady_clock::now();
            auto raw = read(argv[10], size_t(n)*n*sizeof(float));
            std::vector<float> grid(size_t(n)*n);
            std::memcpy(grid.data(), raw.data(), raw.size());
            auto rgba = read(argv[1], size_t(in.colorWidth)*in.colorHeight*4);
            mc2terrain::gi::Source src{grid, n, n*64.f, rgba, in.colorWidth, in.colorHeight,
                                       scalar(argv[7]), scalar(argv[8]), in.worldSpan};
            // Lattice spans the probe domain (x in [-halfMap, halfMap-128], y in [128-halfMap, halfMap]) less a
            // one-unit margin so float rounding never leaves it. Heights: 16 + 64 k above the coarse surface.
            const float half = src.halfMap, spanX = 2*half - 128 - 1, spanY = 2*half - 128 - 1;
            const float x0 = -half, y0 = half - 0.5f, dx = spanX / (nx - 1), dy = spanY / (ny - 1), h0 = 16, dh = 64;
            std::vector<mc2terrain::gi::ProbePos> pos;
            pos.reserve(size_t(nx)*ny*nz);
            for (uint32_t k = 0; k < nz; ++k)
                for (uint32_t j = 0; j < ny; ++j)
                    for (uint32_t i = 0; i < nx; ++i) pos.push_back({x0 + i*dx, y0 - j*dy, h0 + k*dh});
            const auto baked = mc2terrain::gi::bakeProbes(src, pos, rays);
            const mc2terrain::gi::ProbeGrid g{nx, ny, nz, x0, y0, dx, dy, h0, dh, baked};
            const auto bytes = mc2terrain::gi::writeProbeGridSidecar(g, src);
            std::filesystem::create_directories(dir);
            const auto path = dir / (stem + ".gi");
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            out.close();
            if (!out) throw std::runtime_error("GI sidecar write failed");
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::cout << "GIP1 " << path.string() << " probes=" << baked.size() << " bytes=" << bytes.size() << " secs=" << secs << '\n';
            return 0;
        }
        bool customShoreBounds = false;
        std::vector<float> shore;
        for (int i = 6; i < argc; ++i) {
            const std::string option(argv[i]);
            if (option == "--srgb") in.srgb = true;
            else if (option == "--breakup") in.staticBreakup = true;
            else if (option == "--origin" && i + 2 < argc) {
                in.topLeftX = scalar(argv[++i]); in.topLeftY = scalar(argv[++i]);
            } else if (option == "--shore-bounds" && i + 4 < argc) {
                for (float& value : in.shoreBounds) value = scalar(argv[++i]);
                customShoreBounds = true;
            }
            else if (option == "--shore" && i + 4 < argc) {
                const char* path = argv[++i];
                in.shoreWidth = side(argv[++i]); in.shoreHeight = side(argv[++i]);
                in.waterElevation = scalar(argv[++i]);
                auto bytes = read(path, size_t(in.shoreWidth) * in.shoreHeight * sizeof(float));
                shore.resize(bytes.size() / sizeof(float));
                // Authoring f32 input is IEEE little-endian, as on the supported Windows host.
                std::memcpy(shore.data(), bytes.data(), bytes.size());
                in.shore = shore;
                in.followCoast = true;
            } else throw std::runtime_error("unknown or incomplete option");
        }
        if (!customShoreBounds) in.shoreBounds = {in.topLeftX, in.topLeftY, in.worldSpan, in.worldSpan};
        auto rgba = read(argv[1], size_t(in.colorWidth) * in.colorHeight * 4);
        in.rgba = rgba;
        auto asset = mc2terrain::cookSurface(in);
        if (!asset) throw std::runtime_error("invalid cook inputs");
        auto bytes = mc2terrain::encodeSurfaceAsset(*asset);
        std::ofstream file(argv[5], std::ios::binary | std::ios::trunc);
        if (!file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size())))
            throw std::runtime_error("output write failed");
        file.close();
        if (!file) throw std::runtime_error("output close failed");
        std::cout << "TSF1 " << asset->width << 'x' << asset->height << " source=" << asset->sourceHash << " bytes=" << bytes.size() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "terrain_cook: " << error.what() << '\n';
        return 1;
    }
}
