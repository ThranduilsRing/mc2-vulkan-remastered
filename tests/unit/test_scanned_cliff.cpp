#include <ostream>
#include "doctest.h"
#include "scanned_cliff_stream.h"
#include <limits>

namespace {
using namespace mc2::cliff;
using Bytes = std::vector<uint8_t>;

void seal(Bytes& b) {
    const auto sum = checksum(std::span(b).subspan(8));
    std::memcpy(b.data()+4, &sum, 4);
}
Bytes example() {
    Bytes b{'M','1','R','6',0,0,0,0};
    const auto append = [&](const auto& v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        b.insert(b.end(),p,p+sizeof(v));
    };
    for (unsigned l=0; l<levels; ++l) for (unsigned k=0; k<meshes; ++k) {
        constexpr unsigned count[]{346,534,295,3,58,24};
        const unsigned n = k<chunks ? 1u : count[k-chunks];
        append(3u); append(3u); append(n);
        const float y = k<chunks ? 400.f : 0.f;
        for (unsigned v=0; v<3; ++v) append(Vertex{float(v==1),y+float(v==2),0,k<chunks ? 65537u : 0u,0,0,1,0});
        for (unsigned v=0; v<3; ++v) append(uint16_t(v));
        for (unsigned i=0; i<n; ++i)
            append(Pose{{{1,0,0,0},{0,1,0,k<chunks ? 0.f : 400.f},{0,0,1,0}}});
    }
    b.resize(b.size()+width*height*4);
    b.resize(b.size()+textureBytes,1);
    seal(b);
    return b;
}

TEST_CASE("R6 has one atomic mesh, pose, shore and BC7 payload") {
    auto b=example();
    REQUIRE(decode(b));
    CHECK_FALSE(decode({}));
    CHECK_FALSE(decode(std::span(b).first(7)));
    b[0]='x';
    CHECK_FALSE(decode(b));
    b[0]='M';
    b.back()^=1;
    CHECK_FALSE(decode(b));
    seal(b);
    b.push_back(1);
    seal(b);
    CHECK_FALSE(decode(b));
    b.resize(b.size()-2);
    seal(b);
    CHECK_FALSE(decode(b));
    b.resize(41);
    seal(b);
    CHECK_FALSE(decode(b));
}

TEST_CASE("R6 rejects well-checksummed invalid records before upload") {
    const auto good=example();
    const auto reject=[&](size_t offset, auto value) {
        auto b=good;
        std::memcpy(&b[offset],&value,sizeof(value));
        seal(b);
        CHECK_FALSE(decode(b));
    };
    reject(8,0xffffffffu);
    reject(12,5u);
    reject(16,0u);
    reject(20,std::numeric_limits<float>::quiet_NaN());
    reject(20+12,0xffffffffu);
    reject(20+24,0.f);
    reject(20+96,uint16_t(3));
    reject(20+96+6,0.f);
    reject(good.size()-textureBytes-4,std::numeric_limits<float>::infinity());
    reject(good.size()-16,uint8_t(0));
}

// A list of the example headland and one further asset: a one-triangle part on every level, a 2 x 2 grid and a flat chart.
Bytes list(size_t chart, uint32_t parts = 1, float step = 1, float nx = 2, int count = 2) {
    Bytes head = example();
    head.resize(head.size() + chartBytes(photoLayers) - textureBytes, 1);
    seal(head);
    Bytes e{'M','1','R','7',0,0,0,0};
    const auto put = [&](Bytes& to, const auto& v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        to.insert(to.end(), p, p + sizeof(v));
    };
    const float box[6]{0, 0, 0, 1, 1, 1}, param[16]{0, 0, step, nx, 2};
    put(e, box); put(e, param);
    for (unsigned l = 0; l < levels; ++l) {
        put(e, parts);
        if (!parts) continue;
        for (uint32_t v : {3u, 3u, 1u, ~0u}) put(e, v);
        put(e, box);
        for (unsigned v = 0; v < 3; ++v) put(e, Vertex{float(v == 1), float(v == 2), 0, 1, 0, 0, 1, 0});
        for (uint16_t v = 0; v < 3; ++v) put(e, v);
        put(e, Pose{{{1,0,0,0},{0,1,0,0},{0,0,1,0}}});
    }
    e.resize(e.size() + 3*4*sizeof(float));
    const size_t at = e.size();
    e.resize(at + chart, 1);
    if (chart == chart4kBytes()) e[at + 16*(1024u*1024 + 512*1024 + 512)] = 77;   // mip 0, layer 1, first block of the lower right quarter
    seal(e);
    Bytes b{'M','1','C','L',0,0,0,0};
    b[4] = static_cast<uint8_t>(count);
    for (int i = 0; i < count; ++i) {
        const Bytes& part = i ? e : head;
        put(b, static_cast<uint32_t>(part.size()));
        b.insert(b.end(), part.begin(), part.end());
    }
    return b;
}

TEST_CASE("R7 takes a 4096 chart as four 2048 pages and refuses a larger one") {
    const auto asset = decode(list(chart4kBytes()));
    REQUIRE(asset);
    CHECK(asset->extra[0]->tiles.size() == chartBytes(8));
    CHECK(asset->extra[0]->tiles[7*levelBytes(0, 1)] == 77);
    CHECK(asset->table[1 + 12] == 0.f);
    CHECK(asset->table[1 + 13] == 2.f);
    CHECK_FALSE(decode(list(chart4kBytes() + 16)));
}

std::optional<unsigned> plan(const Bytes& b, size_t budget, unsigned asked = 0) {
    size_t fetched = 0;
    auto result = planUpload(b.size(), asked, budget, [&](size_t at, void* dst, size_t bytes) {
        REQUIRE(at + bytes <= b.size());
        std::memcpy(dst, b.data() + at, bytes);
        fetched += bytes;
        return true;
    });
    CHECK(fetched < 8192);
    return result;
}

TEST_CASE("a broken list is refused whole, and a budget drops chart mips") {
    const auto good = list(chartBytes(2), 1, 1, 2, 16);
    REQUIRE(decode(good));
    CHECK(plan(good, size_t(1) << 30) == 0u);
    CHECK(plan(good, size_t(100) << 20) == 1u);
    CHECK(plan(good, size_t(100) << 20, 3) == 3u);
    CHECK_FALSE(plan(good, size_t(40) << 20));
    CHECK_FALSE(decode(list(chartBytes(2), 0)));               // no mesh at any level
    CHECK_FALSE(decode(list(chartBytes(2), 1, 0)));            // grid step 0
    CHECK_FALSE(decode(list(chartBytes(2), 1, std::numeric_limits<float>::quiet_NaN())));
    CHECK_FALSE(decode(list(chartBytes(2), 1, 1, 2.5f)));      // fractional grid
    CHECK_FALSE(decode(list(chartBytes(2), 1, 1, 2, 17)));     // too many entries
    Bytes cut = list(chartBytes(2));
    cut.resize(cut.size() - 16);                               // entry longer than the file
    CHECK_FALSE(plan(cut, maxListBytes));
    CHECK_FALSE(decode(cut));
    Bytes block = list(chartBytes(2));
    block[block.size() - 16] = 0;                              // reserved BC7 mode (and so a wrong checksum)
    CHECK_FALSE(decode(block));
}

}
