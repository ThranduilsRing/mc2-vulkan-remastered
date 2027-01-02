// Counts, per writer, the general-order writes that reach MechWarrior::setGeneralTacOrder (ORDER_DESK tag prints them).
#include "unit_order_desk.h"

#include <array>
#include <atomic>
#include <cstdlib>

#include "../GameOS/gameos/diagnostic_trace.h"
#include "../mclib/mc2fmt.h"

namespace mc2::order_desk {

namespace {
constexpr int kWriters = static_cast<int>(OrderWriter::Count);
// The worker and the main thread both write; the mission-end line reads after the step has joined.
std::array<std::atomic<unsigned>, kWriters> s_counts{};
std::atomic<unsigned> s_absorbed{0};

bool tagOn() {
	static const bool on = mc2_diag::tagRequested("ORDER_DESK");   // the env, not the open trace file: a headless run has none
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

void countWrite(bool absorbed, OrderWriter w, int orderCode, unsigned unitId, const void* caller) {
	arm();
	if (absorbed)
		s_absorbed.fetch_add(1, std::memory_order_relaxed);
	else
		s_counts[static_cast<int>(w)].fetch_add(1, std::memory_order_relaxed);
	if (w == OrderWriter::Unknown && tagOn()) {
		// Every unnamed write names its producer; a write with no source tag is a door still missing.
		mc2::fmt::print_out("[ORDER_DESK] unknown order={:d} unit={:d} source={} caller={:d}{}\n", mc2::fmt::as_i32(orderCode),
			mc2::fmt::as_i32(static_cast<long>(unitId)), mc2::fmt::safe(t_fixedSource ? t_fixedSource : "none"),
			mc2::fmt::as_i32(static_cast<long>(reinterpret_cast<std::uintptr_t>(caller) & 0x7fffffff)), absorbed ? " absorbed=1" : "");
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
	const unsigned goalplan = n(OrderWriter::GoalPlan), hold = n(OrderWriter::EnhancedHold), verb = n(OrderWriter::TechScriptVerb);
	const unsigned magic = n(OrderWriter::MagicRule), retreat = n(OrderWriter::LayerRetreat), attack = n(OrderWriter::LayerAttack);
	if (reset)
		for (auto& c : s_counts) c.store(0, std::memory_order_relaxed);   // writers without a column start the next mission at zero too
	const unsigned absorbed = reset ? s_absorbed.exchange(0, std::memory_order_relaxed) : s_absorbed.load(std::memory_order_relaxed);
	if (tagOn()) {
		auto i = [](unsigned v) { return mc2::fmt::as_i32(static_cast<long>(v)); };
		mc2::fmt::print_out("[ORDER_DESK] writers script={:d} ingress={:d} pilot={:d} reissue={:d} rule={:d} goalplan={:d} hold={:d} verb={:d} magic={:d} retreat={:d} attack={:d} unknown={:d} absorbed={:d}\n",
			i(script), i(ingress), i(pilot), i(reissue), i(rule), i(goalplan), i(hold), i(verb), i(magic), i(retreat), i(attack), i(unknown), i(absorbed));
	}
}
}  // namespace

void missionEnd() { writersLine(true); }

}  // namespace mc2::order_desk
