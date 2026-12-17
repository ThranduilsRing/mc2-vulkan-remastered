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
        const auto got = read(r, 10, 11);
    CHECK(got.ok);
        CHECK(got.count == 4);
        REQUIRE(got.footprints != nullptr);
        // footprints is always the 264-byte in-memory layout; a 520-byte packet is also kept whole in raw (SAVE-SPECIAL-AREA-STRIDE-1216).
        CHECK(static_cast<unsigned char*>(got.footprints)[4 * kRecordBytes64 - 1] == 0xAB);
        CHECK(got.recordSize == rec);
        if (rec == kRecordBytes128) {
            REQUIRE(got.raw != nullptr);
            CHECK(got.rawBytes == 4 * rec);
            CHECK(static_cast<unsigned char*>(got.raw)[4 * rec - 1] == 0xAB);
        } else {
            CHECK(got.raw == nullptr);
        }
        std::free(got.footprints);
        std::free(got.raw);
    }
}

TEST_CASE("special area read: zero count (filler packet) loads as empty") {
    FakeReader r;
    r.putCount(10, 0);
    r.putCount(11, 0);
    const auto got = read(r, 10, 11);
    CHECK(got.ok);
    CHECK(got.count == 0);
    CHECK(got.footprints == nullptr);
}

TEST_CASE("special area read: malformed count packet is never read into the scalar") {
    for (const size_t bytes : {size_t{0}, size_t{2}, sizeof(long) + 4, size_t{64}}) {
        FakeReader r;
        r.putCount(10, 4, bytes);
        r.putBlob(11, 4 * 264);
        const auto got = read(r, 10, 11);
        CHECK_FALSE(got.ok);
        CHECK(r.reads == 0);
        CHECK(got.count == 0);
        CHECK(got.footprints == nullptr);
    }
}

TEST_CASE("special area read: bad selection, bad count or bad footprint size prevents allocation and read") {
    {
        FakeReader r;  // count packet missing
        const auto got = read(r, 10, 11);
        CHECK_FALSE(got.ok);
        CHECK(r.reads == 0);
    }
    {
        FakeReader r;  // count over cap
        r.putCount(10, kMaxCount + 1);
        r.putBlob(11, 264);
        const auto got = read(r, 10, 11);
        CHECK_FALSE(got.ok);
        CHECK(r.reads == 1);  // the count only
        CHECK(got.count == 0);
    }
    {
        FakeReader r;  // negative count
        r.putCount(10, -7);
        r.putBlob(11, 264);
        const auto got = read(r, 10, 11);
        CHECK_FALSE(got.ok);
        CHECK(r.reads == 1);
    }
    for (const size_t bad : {size_t{0}, size_t{263}, size_t{3 * 264 - 4}, size_t{3 * 264 + 4}, size_t{4 * 520}}) {
        FakeReader r;  // 3 records declared, wrong footprint size
        r.putCount(10, 3);
        r.putBlob(11, bad);
        const auto got = read(r, 10, 11);
        CHECK_FALSE(got.ok);
        CHECK(r.reads == 1);  // footprint packet never read
        CHECK(got.count == 0);
        CHECK(got.footprints == nullptr);
    }
    {
        FakeReader r;  // footprint packet missing
        r.putCount(10, 3);
        const auto got = read(r, 10, 11);
        CHECK_FALSE(got.ok);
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
    const auto got = read(s, 10, 11);
    CHECK_FALSE(got.ok);
    CHECK(got.count == 0);
    CHECK(got.footprints == nullptr);
}

// SAVE-SPECIAL-AREA-STRIDE-1216 (Fable save review M1). RED on base: the loader handed the 520-byte packet out as the record array,
// so record 1 was read at offset 264 (inside record 0's cells) and the next save wrote count * 264 bytes of it.
namespace {
std::vector<unsigned char> record(size_t recordSize, short row, short col, short preNumCells, short numCells, short cellSeed) {
    std::vector<unsigned char> b(recordSize, 0);
    const short head[4] = {row, col, preNumCells, numCells};
    std::memcpy(b.data(), head, sizeof(head));
    for (size_t off = 8, k = 0; off + 2 <= recordSize; off += 2, ++k) {
        const short v = static_cast<short>(cellSeed + k);
        std::memcpy(b.data() + off, &v, 2);
    }
    return b;
}
short shortAt(const void* base, size_t off) {
    short v = 0;
    std::memcpy(&v, static_cast<const unsigned char*>(base) + off, 2);
    return v;
}
}  // namespace

TEST_CASE("special area stride: 128-cell records are re-strided so record i is at i * 264") {
    FakeReader r;
    r.putCount(10, 2);
    auto a = record(kRecordBytes128, 11, 12, 3, 40, 100);
    auto b = record(kRecordBytes128, 21, 22, 4, 50, 900);
    std::vector<unsigned char> pkt(a);
    pkt.insert(pkt.end(), b.begin(), b.end());
    r.packets[11] = pkt;
    const auto got = read(r, 10, 11);
    REQUIRE(got.ok);
    REQUIRE(got.count == 2);
    REQUIRE(got.footprints != nullptr);
    CHECK(shortAt(got.footprints, 0) == 11);
    CHECK(shortAt(got.footprints, 2) == 12);
    CHECK(shortAt(got.footprints, kRecordBytes64 + 0) == 21);   // record 1 row
    CHECK(shortAt(got.footprints, kRecordBytes64 + 2) == 22);   // record 1 col
    CHECK(shortAt(got.footprints, kRecordBytes64 + 6) == 50);   // record 1 numCells
    CHECK(shortAt(got.footprints, kRecordBytes64 + 8) == 900);  // record 1 first cell
    CHECK(shortAt(got.footprints, kRecordBytes64 + kRecordBytes64 - 2) == static_cast<short>(900 + 127));  // record 1 cell 63 col
    CHECK(got.clampedRecords == 0);
    std::free(got.footprints);
    std::free(got.raw);
}

TEST_CASE("special area stride: a 520-byte packet round-trips byte for byte through the save form") {
    FakeReader r;
    r.putCount(10, 3);
    std::vector<unsigned char> pkt;
    for (short i = 0; i < 3; ++i) {
        auto rec = record(kRecordBytes128, static_cast<short>(i + 1), static_cast<short>(i + 2), 0, static_cast<short>(i == 2 ? 100 : 10), static_cast<short>(i * 1000));
        pkt.insert(pkt.end(), rec.begin(), rec.end());
    }
    r.packets[11] = pkt;
    const auto got = read(r, 10, 11);
    REQUIRE(got.ok);
    REQUIRE(got.raw != nullptr);
    CHECK(got.recordSize == kRecordBytes128);
    CHECK(got.rawBytes == pkt.size());
    CHECK(got.clampedRecords == 1);                                       // record 2 had 100 cells
    CHECK(shortAt(got.footprints, 2 * kRecordBytes64 + 6) == kMaxCells64);  // clamped so calcSubAreas never reads past cells[64]
    const auto form = saveForm(got.footprints, got.count, got.raw, got.rawBytes, got.footprints, got.count);
    REQUIRE(form.bytes == pkt.size());
    CHECK(std::memcmp(form.data, pkt.data(), pkt.size()) == 0);
    // Records that no longer belong to the kept packet (rebuilt or a different count) save as 264-byte records.
    CHECK(saveForm(got.footprints, 2, got.raw, got.rawBytes, got.footprints, got.count).bytes == 2 * kRecordBytes64);
    int other = 0;
    CHECK(saveForm(got.footprints, got.count, got.raw, got.rawBytes, &other, got.count).data == got.footprints);
    std::free(got.footprints);
    std::free(got.raw);
}

TEST_CASE("special area stride: a 264-byte packet keeps no raw copy and saves the live records") {
    FakeReader r;
    r.putCount(10, 2);
    auto a = record(kRecordBytes64, 1, 2, 0, 64, 5);
    auto b = record(kRecordBytes64, 3, 4, 0, 64, 7);
    std::vector<unsigned char> pkt(a);
    pkt.insert(pkt.end(), b.begin(), b.end());
    r.packets[11] = pkt;
    const auto got = read(r, 10, 11);
    REQUIRE(got.ok);
    CHECK(got.raw == nullptr);
    CHECK(got.recordSize == kRecordBytes64);
    CHECK(std::memcmp(got.footprints, pkt.data(), pkt.size()) == 0);
    const auto form = saveForm(got.footprints, got.count, nullptr, 0, nullptr, 0);
    CHECK(form.data == got.footprints);
    CHECK(form.bytes == pkt.size());
    std::free(got.footprints);
}
