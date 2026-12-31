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

TEST_CASE("R6 indirect indices are local and addresses restart at the chosen level") {
    const auto asset = decode(example());
    REQUIRE(asset);
    const auto stream = pack(*asset);
    for (unsigned l=0;l<levels;++l) {
        const auto base = l*meshes*sizeof(Record);
        const unsigned last = (l+1)*meshes-1;
        Record record;
        Draw draw;
        std::memcpy(&record,stream.bytes.data()+last*sizeof(record),sizeof(record));
        std::memcpy(&draw,stream.bytes.data()+stream.commands+last*sizeof(draw),sizeof(draw));
        CHECK(record.visualMode == -5);
        CHECK(draw.instances == 24);
        CHECK(draw.firstIndex == last*3);
        const auto& m = asset->lod[l].back();
        CHECK(std::memcmp(stream.bytes.data()+base+16*record.vertex,m.vertices.data(),3*sizeof(Vertex))==0);
        CHECK(std::memcmp(stream.bytes.data()+base+16*record.pose,m.instances.data(),24*sizeof(Pose))==0);
    }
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
    const auto wide = decode(list(chartBytes(16)));   // 8192 x 4096: eight pages, four to a row
    REQUIRE(wide);
    CHECK(wide->table[1 + 13] == 4.f);
    CHECK_FALSE(wide->replaced());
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

TEST_CASE("R6 checks the packed size before fetching payloads") {
    auto b = example();
    const auto a = decode(b);
    REQUIRE(a);
    const size_t needed = pack(*a).bytes.size() + a->tiles.size() + sizeof(float) * (a->surface.size() + a->table.size());
    CHECK(plan(b, needed) == 0u);
    CHECK_FALSE(plan(b, needed - 1));
    b[3] = '5';
    CHECK_FALSE(plan(b, needed));
    CHECK_FALSE(planUpload(maxListBytes + 1, 0, needed, [](size_t, void*, size_t) { FAIL("read oversized file"); return false; }));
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

TEST_CASE("R6 adjusts only the cut in the shadow copy while a provider is present") {
    auto asset = std::make_shared<Asset>();
    asset->surface.resize(width*height,430.f);
    // At world (0,640), the optical chart sample is (304,120).
    asset->surface[120*width+304] = 511.f;
    auto previous = current.exchange(asset);
    CHECK_FALSE(drawnAsset());
    asset->drawable = true;
    CHECK(drawnAsset() == asset);
    for (const int side : {100,397}) {
        const int scale = side == 100 ? 1 : 4;
        std::vector<float> dst(side*side,350.f);
        shadowHeights(dst,side,drawnAsset().get());
        CHECK(dst[scale*(45*side+50)] == 511.f);
        CHECK(dst[scale*(45*side+51)] == 430.f);
        CHECK(dst[scale*(45*side+55)] == 350.f);
        CHECK(dst[scale*(48*side+50)] == 350.f);
    }
    asset->drawable = false;
    std::vector<float> stock(10000,350.f);
    shadowHeights(stock,100,drawnAsset().get());
    CHECK(stock[4550] == 350.f);
    std::weak_ptr<const Asset> weak = asset;
    current.store(previous);
    asset.reset();
    CHECK(weak.expired());
}
}
