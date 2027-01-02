// Trigger: code/techbrain_allied.h (allied lance rules).
#include "doctest.h"

#include "techbrain_allied.h"

#include <cstring>
#include <vector>

using namespace mc2::techbrain;

namespace {
struct Writer {
	std::vector<unsigned char> bytes;
	template <class... T> void operator()(const T&... v) { (put(&v, sizeof(T)), ...); }
	void put(const void* p, std::size_t n) { bytes.insert(bytes.end(), static_cast<const unsigned char*>(p), static_cast<const unsigned char*>(p) + n); }
};
struct Reader {
	const std::vector<unsigned char>& bytes;
	std::size_t at = 0;
	template <class... T> void operator()(T&... v) { (get(&v, sizeof(T)), ...); }
	void get(void* p, std::size_t n) { std::memcpy(p, bytes.data() + at, n); at += n; }
};
} // namespace

TEST_CASE("unit allied target: the player's sightings join fire, ally-only ones surprise") {
	const std::vector<Seen> a = {{1, 400, false, true}, {2, 700, true, false}, {3, 900, true, true}};
	CHECK(spottedCount(a) == 2);
	const AlliedPick p = alliedTarget(a);
	CHECK(p.target == 2);
	CHECK(p.joinFire);

	const std::vector<Seen> b = {{4, 500, false, true}, {5, 400, false, true}};
	const AlliedPick q = alliedTarget(b);
	CHECK(q.target == 5);
	CHECK_FALSE(q.joinFire);

	CHECK(alliedTarget({}).target == 0);
	const std::vector<Seen> none = {{6, 100, false, false}};
	CHECK(alliedTarget(none).target == 0);
}

TEST_CASE("unit allied counts: first detection counts once, for the player when both saw it") {
	AlliedCounts c;
	std::vector<std::uint64_t> known;
	const std::vector<Seen> s1 = {{1, 300, true, false}, {2, 400, false, true}, {2, 400, false, true}, {9, 50, false, false}};
	noteSeen(c, s1, known);
	CHECK(c.spottedFirst == 1);
	const std::vector<Seen> s2 = {{1, 300, true, false}, {2, 400, true, true}};
	noteSeen(c, s2, known);
	CHECK(c.spottedFirst == 1);
	const std::vector<Seen> s3 = {{3, 300, true, true}, {3, 300, true, false}};
	noteSeen(c, s3, known);
	CHECK(c.spottedFirst == 2);
}

TEST_CASE("unit allied blind seconds only while the allies fire with nothing spotted") {
	AlliedCounts c;
	for (int i = 0; i < 3; ++i) noteFight(c, true, 0, 1.0f);
	for (int i = 0; i < 2; ++i) noteFight(c, true, 1, 1.0f);
	noteFight(c, false, 0, 1.0f);
	CHECK(c.blindSeconds == doctest::Approx(3.0f));
}

TEST_CASE("unit allied speech is limited to one line in twenty seconds") {
	float last = -1.0f;
	CHECK(alliedMaySay(last, 0.0f));
	CHECK_FALSE(alliedMaySay(last, 10.0f));
	CHECK(alliedMaySay(last, 20.0f));
	CHECK_FALSE(alliedMaySay(last, 39.0f));
	CHECK(alliedMaySay(last, 40.0f));
}

TEST_CASE("unit allied counts survive a write and a read archive") {
	AlliedCounts c{4, 3, 7.5f};
	Writer w;
	serialize(w, c);
	AlliedCounts d;
	Reader r{w.bytes};
	serialize(r, d);
	CHECK((d.spottedFirst == c.spottedFirst && d.alliesAlive == c.alliesAlive && d.blindSeconds == c.blindSeconds));
}
