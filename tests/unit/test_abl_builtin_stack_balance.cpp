// tests/unit/test_abl_builtin_stack_balance.cpp
//
// A native ABL builtin registered with a typed return must leave the interpreter stack where its signature says, whether or not its
// body pushes the result. Imported MC2X missions (Dragon_Rock, Crater_Clean_Out, Desert_Heat, Disaster_Strike, Fire_Swamp) call
// `stopmusic;`, a builtin registered as returning integer whose body pushes nothing: the statement popped a result that was never
// pushed, the next push overwrote the module's local `Position aPoint` array pointer, and the module's `return` freed that garbage as
// "a block the environment does not own". Real compiler and interpreter (the mc2 object set), one module run per case.

#include "doctest.h"
#include "abl.h"
#include "ablscan.h"
#include "ablexec.h"

#include <cstring>
#include <map>
#include <string>

namespace {

struct Fixture {
	std::map<std::string, std::string> sources;
	std::string fatal;
	struct Reader { std::string text; size_t offset = 0; };
	static Fixture* current;
	static long open(void** file, const char* name) {
		const auto found = current->sources.find(name);
		if (found == current->sources.end()) return -1;
		*file = new Reader{found->second};
		return 0;
	}
	static long close(void** file) { delete static_cast<Reader*>(*file); *file = nullptr; return 0; }
	static bool eof(void* file) { const auto& r = *static_cast<Reader*>(file); return r.offset == r.text.size(); }
	static long read(void* file, unsigned char* buffer, long length) {
		auto& r = *static_cast<Reader*>(file);
		long count = 0;
		while (count < length && r.offset < r.text.size()) buffer[count++] = static_cast<unsigned char>(r.text[r.offset++]);
		return count;
	}
	static long remaining(void* file) { const auto& r = *static_cast<Reader*>(file); return static_cast<long>(r.text.size() - r.offset); }
	decltype(ABLFile::remainingCB) savedRemaining = ABLFile::remainingCB;
	Fixture() {
		current = this;
		ABLi_init(65536, 20480, 20, 100, nullptr, open, close, eof, read, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
			nullptr, nullptr, nullptr, [](long, const char* message) { current->fatal += message; });
		ABLFile::remainingCB = remaining;
	}
	~Fixture() {
		ABLi_close();
		ABLFile::remainingCB = savedRemaining;
		current = nullptr;
	}
};
Fixture* Fixture::current = nullptr;

long probeDepth = -1;  // interpreter stack depth above the frame base, sampled by the `probe` builtin
void probe() { probeDepth = static_cast<long>(g_ablExec->tos - g_ablExec->stackFrameBasePtr); ABLi_pushInteger(0); }
int calls = 0;  // the dispatcher skips a callback below the Windows code-address floor; a test that never ran its builtin proves nothing
void pushesNothing() { ++calls; }                      // typed "i", result forgotten (the stopmusic shape)
void popsOneArgPushesNothing() { ++calls; ABLi_popInteger(); }  // typed "i" with one argument, result forgotten (the setradio shape)
void pushesTwo() { ++calls; ABLi_pushInteger(1); ABLi_pushInteger(2); }  // void signature, leaks a slot
void wellFormed() { ++calls; ABLi_pushInteger(7); }

// A module shaped like the failing missions: a local array first in the frame, statements that push after the builtin call.
std::string module(const char* call) {
	return std::string("module m : integer;\nvar\nstatic integer result;\nstatic boolean again;\ninteger[3] local;\ncode\n") + call +
		"\nprobe;\nresult = 0;\nresult = 5;\nreturn (result);\nendmodule.\n";
}

long run(Fixture& fixture, const char* call) {
	fixture.sources["m.abl"] = module(call);
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	ABLModule m;
	REQUIRE(m.init(handle) == ABL_NO_ERR);
	calls = 0;
	probeDepth = -1;
	m.execute();
	REQUIRE(calls == 1);
	return m.getStaticData()[0].integer;  // `result`, assigned after the builtin call
}

// The probe runs with the frame header (4 slots) and the one local array on the stack; the probe has no arguments, so the depth is
// where the frame left it when the builtin before it kept its contract.
constexpr long kFrameDepth = 4;

}  // namespace

TEST_CASE("ABL builtin stack balance: a typed-return builtin that pushes nothing does not corrupt the frame")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbnoresult", false, nullptr, "i", pushesNothing);
	CHECK(run(fixture, "tbnoresult;") == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
}

TEST_CASE("ABL builtin stack balance: arguments are consumed and the missing result slot is supplied")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbarg", false, "i", "i", popsOneArgPushesNothing);
	CHECK(run(fixture, "tbarg(3);") == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
}

TEST_CASE("ABL builtin stack balance: a void builtin that leaks slots is trimmed")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbleak", false, nullptr, nullptr, pushesTwo);
	CHECK(run(fixture, "tbleak;") == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
}

TEST_CASE("ABL builtin stack balance: a well-formed builtin keeps its result")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbok", false, nullptr, "i", wellFormed);
	CHECK(run(fixture, "result = tbok;") == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
}

// isgateopen contract (HUNT-021-05): registered "i" -> "b"; the body must pop the id and push the gate state (missing gate = false).
// The real binding links the game object set, so these mirror its exact stack discipline.
namespace {
bool gateOpenFor(long id) { return id == 3; }
void gateQuery() { ++calls; const long id = ABLi_popInteger(); ABLi_pushBoolean(gateOpenFor(id)); }
}  // namespace

TEST_CASE("ABL gate query: id is consumed, compound expressions and later statements stay correct")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("gq", false, "i", "b", gateQuery);
	fixture.sources["m.abl"] = "module m : integer;\nvar\nstatic integer result;\nstatic boolean again;\ninteger[3] local;\ncode\n"
		"again = gq(3) and not gq(9);\nprobe;\nresult = 0;\nresult = 5;\nreturn (result);\nendmodule.\n";
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	ABLModule m;
	REQUIRE(m.init(handle) == ABL_NO_ERR);
	calls = 0;
	probeDepth = -1;
	m.execute();
	CHECK(calls == 2);
	CHECK(m.getStaticData()[1].integer == 1);  // open gate AND NOT missing gate
	CHECK(m.getStaticData()[0].integer == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
}
