// Counts, per writer, the general-order writes that reach MechWarrior::setGeneralTacOrder (ORDER_DESK tag prints them).
#include "unit_order_desk.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>

#include "../GameOS/gameos/diagnostic_trace.h"

namespace mc2::order_desk {

namespace {
constexpr int kWriters = static_cast<int>(OrderWriter::Count);
// The worker and the main thread both write; the mission-end line reads after the step has joined.
std::array<std::atomic<unsigned>, kWriters> s_counts{};
std::atomic<unsigned> s_absorbed{0};

bool tagOn() {
	static const bool on = mc2_diag::tagEnabled("ORDER_DESK");
	return on;
}
}  // namespace
namespace { void writersLine(bool reset); }

void arm() {
	// A headless run that ends on its tick limit is killed without a mission end: with the tag on the running totals are also
	// printed every 250 steps, so the last line of such a run is its total.
	static unsigned step = 0;
	if (tagOn() && ++step % 250 == 0)
		writersLine(false);
}

void countWrite(bool absorbed, int orderCode, unsigned unitId, const void* caller) {
	arm();
	const OrderWriter w = current();
	if (absorbed)
		s_absorbed.fetch_add(1, std::memory_order_relaxed);
	else
		s_counts[static_cast<int>(w)].fetch_add(1, std::memory_order_relaxed);
	if (w == OrderWriter::Unknown && tagOn()) {
		// Every unnamed write names its producer; a write with no source tag is a door still missing.
		std::fprintf(stdout, "[ORDER_DESK] unknown order=%d unit=%u source=%s caller=%p%s\n", orderCode, unitId,
			t_fixedSource ? t_fixedSource : "none", caller, absorbed ? " absorbed=1" : "");
		std::fflush(stdout);
	}
}

namespace {
void writersLine(bool reset) {
	auto n = [reset](OrderWriter w) {
		auto& c = s_counts[static_cast<int>(w)];
		return reset ? c.exchange(0, std::memory_order_relaxed) : c.load(std::memory_order_relaxed);
	};
	const unsigned script = n(OrderWriter::Script), ingress = n(OrderWriter::Ingress), pilot = n(OrderWriter::PilotLance);
	const unsigned reissue = n(OrderWriter::Reissue), rule = n(OrderWriter::GameRule), unknown = n(OrderWriter::Unknown);
	if (reset)
		for (auto& c : s_counts) c.store(0, std::memory_order_relaxed);   // writers without a column start the next mission at zero too
	const unsigned absorbed = reset ? s_absorbed.exchange(0, std::memory_order_relaxed) : s_absorbed.load(std::memory_order_relaxed);
	if (tagOn()) {
		std::fprintf(stdout, "[ORDER_DESK] writers script=%u ingress=%u pilot=%u reissue=%u rule=%u unknown=%u absorbed=%u\n",
			script, ingress, pilot, reissue, rule, unknown, absorbed);
		std::fflush(stdout);
	}
}
}  // namespace

void missionEnd() { writersLine(true); }

}  // namespace mc2::order_desk
