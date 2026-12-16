// tests/unit/test_special_area_packets.cpp
//
// SAVE-SPECIAL-AREA-PACKETS-1216: the special-area count/footprint packets are validated before any read or
// allocation (mclib/special_area_packets.h, used by MOVE_readData). Offline.
#include "doctest.h"
#include "special_area_packets.h"

#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

using namespace mc2::special_area_packets;

namespace {
struct FakeReader {
    std::map<int, std::vector<unsigned char>> packets;
    int selected = -1;
    int selects = 0, reads = 0;
    int shortBy = 0;  // reads return this many bytes fewer than the packet size
    int select(int pkt) {
        ++selects;
        if (!packets.count(pkt)) return -1;
        selected = pkt;
        return 0;
    }
    int size() { return static_cast<int>(packets[selected].size()); }
    int read(int pkt, unsigned char* buf) {
        ++reads;
        const auto& p = packets[pkt];
        std::memcpy(buf, p.data(), p.size());
        return static_cast<int>(p.size()) - shortBy;
    }
    void putCount(int pkt, long v, size_t bytes = sizeof(long)) {
        std::vector<unsigned char> b(bytes, 0);
        std::memcpy(b.data(), &v, bytes < sizeof(v) ? bytes : sizeof(v));
        packets[pkt] = b;
    }
    void putBlob(int pkt, size_t bytes) { packets[pkt] = std::vector<unsigned char>(bytes, 0xAB); }
};
}  // namespace

TEST_CASE("special area validate: supported layouts and writer-compatible zero count") {
    CHECK(validate(sizeof(long), 3, 3 * 264).ok);
    CHECK(validate(sizeof(long), 3, 3 * 264).recordSize == 264);
    CHECK(validate(sizeof(long), 3, 3 * 520).ok);
    CHECK(validate(sizeof(long), 3, 3 * 520).allocBytes == 3 * 520);
    // zero count: the writer emits a count packet plus a sizeof(long) filler (no footprint records).
    CHECK(validate(sizeof(long), 0, sizeof(long)).ok);
    CHECK(validate(sizeof(long), 0, sizeof(long)).allocBytes == 0);
    CHECK(validate(sizeof(long), kMaxCount, kMaxCount * kRecordBytes128).ok);
}

TEST_CASE("special area validate: rejects inconsistent sizes") {
    CHECK_FALSE(validate(sizeof(long) + 4, 3, 3 * 264).ok);   // oversized count packet
    CHECK_FALSE(validate(2, 3, 3 * 264).ok);                  // short count packet
    CHECK_FALSE(validate(sizeof(long), -1, 0).ok);
    CHECK_FALSE(validate(sizeof(long), kMaxCount + 1, (kMaxCount + 1) * 264).ok);
    CHECK_FALSE(validate(sizeof(long), 3, 3 * 264 - 1).ok);   // not a supported multiple
    CHECK_FALSE(validate(sizeof(long), 3, 2 * 264).ok);       // short packet
    CHECK_FALSE(validate(sizeof(long), 3, 3 * 264 + 264).ok); // oversized packet
    CHECK_FALSE(validate(sizeof(long), 3, 0).ok);
}

TEST_CASE("special area read: valid 64-cell and 128-cell packets load") {
    for (const size_t rec : {kRecordBytes64, kRecordBytes128}) {
        FakeReader r;
        r.putCount(10, 4);
        r.putBlob(11, 4 * rec);
        long count = -1;
        void* fp = nullptr;
        CHECK(read(r, 10, 11, count, fp));
        CHECK(count == 4);
        REQUIRE(fp != nullptr);
        CHECK(static_cast<unsigned char*>(fp)[4 * rec - 1] == 0xAB);
        std::free(fp);
    }
}

TEST_CASE("special area read: zero count (filler packet) loads as empty") {
    FakeReader r;
    r.putCount(10, 0);
    r.putCount(11, 0);
    long count = -1;
    void* fp = &r;
    CHECK(read(r, 10, 11, count, fp));
    CHECK(count == 0);
    CHECK(fp == nullptr);
}

TEST_CASE("special area read: malformed count packet is never read into the scalar") {
    for (const size_t bytes : {size_t{0}, size_t{2}, sizeof(long) + 4, size_t{64}}) {
        FakeReader r;
        r.putCount(10, 4, bytes);
        r.putBlob(11, 4 * 264);
        long count = 99;
        void* fp = &r;
        CHECK_FALSE(read(r, 10, 11, count, fp));
        CHECK(r.reads == 0);
        CHECK(count == 0);
        CHECK(fp == nullptr);
    }
}

TEST_CASE("special area read: bad selection, bad count or bad footprint size prevents allocation and read") {
    {
        FakeReader r;  // count packet missing
        long count = 5; void* fp = &r;
        CHECK_FALSE(read(r, 10, 11, count, fp));
        CHECK(r.reads == 0);
    }
    {
        FakeReader r;  // count over cap
        r.putCount(10, kMaxCount + 1);
        r.putBlob(11, 264);
        long count = 5; void* fp = &r;
        CHECK_FALSE(read(r, 10, 11, count, fp));
        CHECK(r.reads == 1);  // the count only
        CHECK(count == 0);
    }
    {
        FakeReader r;  // negative count
        r.putCount(10, -7);
        r.putBlob(11, 264);
        long count = 5; void* fp = &r;
        CHECK_FALSE(read(r, 10, 11, count, fp));
        CHECK(r.reads == 1);
    }
    for (const size_t bad : {size_t{0}, size_t{263}, size_t{3 * 264 - 4}, size_t{3 * 264 + 4}, size_t{4 * 520}}) {
        FakeReader r;  // 3 records declared, wrong footprint size
        r.putCount(10, 3);
        r.putBlob(11, bad);
        long count = 5; void* fp = &r;
        CHECK_FALSE(read(r, 10, 11, count, fp));
        CHECK(r.reads == 1);  // footprint packet never read
        CHECK(count == 0);
        CHECK(fp == nullptr);
    }
    {
        FakeReader r;  // footprint packet missing
        r.putCount(10, 3);
        long count = 5; void* fp = &r;
        CHECK_FALSE(read(r, 10, 11, count, fp));
        CHECK(r.reads == 1);
    }
}

TEST_CASE("special area read: a short footprint read clears state") {
    FakeReader r;
    r.putCount(10, 3);
    r.putBlob(11, 3 * 264);
    // short only on the footprint read: fake a short read after the count read succeeds
    struct ShortAfterCount : FakeReader {
        int read(int pkt, unsigned char* buf) {
            const int n = FakeReader::read(pkt, buf);
            return pkt == 11 ? n - 1 : n;
        }
    } s;
    s.packets = r.packets;
    long count = 5; void* fp = &r;
    CHECK_FALSE(read(s, 10, 11, count, fp));
    CHECK(count == 0);
    CHECK(fp == nullptr);
}
