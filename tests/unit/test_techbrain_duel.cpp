#include "doctest.h"
#include "techbrain_duel.h"
#include "save_archive.h"

#include <vector>

using namespace mc2::techbrain;

namespace {
Candidate at(std::uint64_t wid, float d) { return Candidate{wid, d, 1.0f, 0, 1.0f}; }
}

TEST_CASE("unit duel: claims give each warrior one enemy and the odd one waits") {
	const Candidate enemies[] = {at(101, 100.0f), at(102, 200.0f)};
	std::vector<Claim> claims;
	int got[3];
	for (int w = 0; w < 3; ++w) {
		got[w] = duelChoose(1 + w, enemies, claims);
		if (got[w] != kNoTarget) claims.push_back({enemies[got[w]].wid, std::uint64_t(1 + w)});
	}
	CHECK(got[0] == 0);
	CHECK(got[1] == 1);
	CHECK(got[2] == kNoTarget);
	claims.erase(claims.begin());
	CHECK(duelChoose(3, enemies, claims) == 0);
}

TEST_CASE("unit duel: an opponent beyond the leash is let go for a free enemy") {
	const Candidate far[] = {at(102, 300.0f), at(101, 650.0f)};
	const Claim claims[] = {{101, 1}};
	CHECK(duelChoose(1, far, claims) == 0);
	const Candidate near[] = {at(102, 300.0f), at(101, 500.0f)};
	CHECK(duelChoose(1, near, claims) == 1);
}

TEST_CASE("unit duel: a second hit by the same offender inside the window is one offence") {
	DuelSide s;
	CHECK(duelHit(s, 5, true, false, 0.0f, 1) == DuelVerdict::Honoured);
	CHECK(duelHit(s, 7, false, false, 1.0f, 1) == DuelVerdict::Warned);
	CHECK(duelHit(s, 7, false, false, 4.0f, 1) == DuelVerdict::Warned);
	CHECK(s.offences == 1);
	CHECK(duelHit(s, 7, false, false, 7.0f, 1) == DuelVerdict::Broken);
}

TEST_CASE("unit duel: a hit with no unit behind it breaks the word at once, paired or not") {
	DuelSide s;
	CHECK(duelHit(s, 0, false, false, 0.0f, 3) == DuelVerdict::Broken);
	DuelSide t;
	CHECK(duelHit(t, 0, false, true, 0.0f, 3) == DuelVerdict::Broken);
	CHECK(duelHit(t, 5, true, false, 1.0f, 3) == DuelVerdict::Broken);
}

TEST_CASE("unit duel: with no warnings another's opponent breaks the word, a paired attacker on a waiting victim counts") {
	DuelSide s;
	CHECK(duelHit(s, 9, false, false, 0.0f, 0) == DuelVerdict::Broken);
}

TEST_CASE("unit duel: a hit on an unpaired victim makes a pair and costs nothing") {
	DuelSide s;
	CHECK(duelHit(s, 9, false, true, 0.0f, 0) == DuelVerdict::Honoured);
	CHECK(s.offences == 0);
}

TEST_CASE("unit duel: the side survives the save archive and a bad verdict byte reads Broken") {
	DuelSide s;
	duelHit(s, 7, false, false, 2.5f, 2);
	REQUIRE(s.verdict == DuelVerdict::Warned);
	mc2::save::Archive out;
	serialize(out, s);
	REQUIRE(out.good());
	mc2::save::Archive in(out.bytes());
	DuelSide r;
	serialize(in, r);
	CHECK(in.finish());
	CHECK(r.offender == s.offender);
	CHECK(r.at == s.at);
	CHECK(r.offences == s.offences);
	CHECK(r.verdict == DuelVerdict::Warned);
	auto bad = out.bytes();
	bad.back() = 7;   // the verdict byte is last
	mc2::save::Archive in2(bad);
	DuelSide b;
	serialize(in2, b);
	CHECK(b.verdict == DuelVerdict::Broken);
}

TEST_CASE("unit duel: a disabled or nearly dead target is beaten") {
	CHECK(duelBeaten(true, 1.0f));
	CHECK(duelBeaten(false, 0.1f));
	CHECK_FALSE(duelBeaten(false, 0.5f));
}
