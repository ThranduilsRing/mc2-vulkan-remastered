// tests/unit/test_abl_builtin_stack_balance.cpp
//
// A native ABL builtin registered with a typed return must leave the interpreter stack where its signature says, whether or not its
// body pushes the result. Imported MC2X missions (Dragon_Rock, Crater_Clean_Out, Desert_Heat, Disaster_Strike, Fire_Swamp) call
// `stopmusic;`, a builtin registered as returning integer whose body pushes nothing: the statement popped a result that was never
// pushed, the next push overwrote the module's local `Position aPoint` array pointer, and the module's `return` freed that garbage as
// "a block the environment does not own". Real compiler and interpreter (the mc2 object set), one module run per case.

#include "doctest.h"
#include "ablmc2_internal.h"
#include "abl.h"
#include "ablscan.h"
#include "ablenv.h"
#include "ablexec.h"

#include "Gates/gate_cold.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <string>
#include <utility>
#include <vector>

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
		ABLi_init(65536, 20480, 20, 100,
			nullptr, open, close, eof, read,
			nullptr, nullptr, nullptr, nullptr, // read integer, long, string, line
			nullptr, nullptr, nullptr, nullptr, nullptr, // write callbacks
			nullptr, [](long, const char* message) { current->fatal += message; });
		ABLFile::remainingCB = remaining;
	}
	~Fixture() {
		ABLi_close();
		ABLFile::remainingCB = savedRemaining;
		current = nullptr;
	}
};
Fixture* Fixture::current = nullptr;

TEST_CASE("ABL rejects a self-referencing constant") {
	Fixture fixture;
	fixture.sources["m.abl"] = "module m;\nconst n = n;\ncode\nendmodule.\n";
	CHECK(ABLi_preProcess("m.abl") == -1);
}

TEST_CASE("ABL nested includes use the current directory") {
	Fixture fixture;
	fixture.sources["m.abl"] = "module m;\n#include_ \"sub/rules.abi\"\ncode\nendmodule.\n";
	fixture.sources["sub/rules.abi"] = "#include_ \"constants.abi\"\n";
	fixture.sources["sub/constants.abi"] = "const n = 1;\n";
	CHECK(ABLi_preProcess("m.abl") >= 0);
}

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

// Debug builds reject function handles before evaluating their arguments.
#ifdef NDEBUG
// callfunction is a stub and setstate does nothing outside a state machine; both still have to consume their one argument.
TEST_CASE("ABL builtin stack balance: callfunction and setstate consume their argument in a plain module")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbok", false, nullptr, "i", wellFormed);
	CHECK(run(fixture, "callfunction(3);\nsetstate(1);\nresult = tbok;") == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
}

#endif

TEST_CASE("ABL builtin stack balance: a refused callback consumes its arguments and the next statement still runs")
{
	static int notCode = 0;
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbarbad", false, "ii", "i", reinterpret_cast<void (*)()>(&notCode));
	fixture.sources["m.abl"] = "module m : integer;\nvar\nstatic integer result;\nstatic integer after;\ncode\n"
		"result = tbarbad(3, 4);\nafter = 5;\nreturn (after);\nendmodule.\n";
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	ABLModule m;
	REQUIRE(m.init(handle) == ABL_NO_ERR);
	m.execute();
	CHECK(m.getStaticData()[0].integer == 0);
	CHECK(m.getStaticData()[1].integer == 5);
	CHECK(fixture.fatal.empty());
}

// A body that reads fewer arguments than it declares left the code cursor inside the list and the statement loop never ended.
void readsOneOfThree() { ++calls; ABLi_popInteger(); }
TEST_CASE("ABL builtin argument count: a body that reads less than it declares logs and the next statement runs")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbshort", false, "iii", nullptr, readsOneOfThree);
	ABLi_addFunction("setsalvage", false, "iii", "b", execSetSalvage);
	ABLi_addFunction("setsalvagestatus", false, "ib", "b", execSetSalvageStatus);
	ABLi_addFunction("addprisoner", false, "ii", "i", execAddPrisoner);
	ABLi_addFunction("sortweapons", false, "Iii", "i", execSortWeapons);
	GameObjectPtr savedObject = CurObject;
	CurObject = nullptr;
	CHECK(run(fixture, "tbshort(1, 2, 3);\nsetsalvage(1, 2, 3);\nsetsalvagestatus(1, true);\naddprisoner(1, 2);\nsortweapons(local, 3, 0);") == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
	CurObject = savedObject;
}

// isgateopen contract (HUNT-021-05): the REAL binding (registered "i" -> "b") must pop the id and push the gate state; an absent gate
// reads false. Id -1 names CurObject, null here, so the lookup misses without needing an object manager.
TEST_CASE("ABL gate query: the real isgateopen consumes its id; compound expressions and later statements stay correct")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("isgateopen", false, "i", "b", execIsGateOpen);
	CurObject = nullptr;
	fixture.sources["m.abl"] = "module m : integer;\nvar\nstatic integer result;\nstatic boolean again;\ninteger[3] local;\ncode\n"
		"again = not isgateopen(-1) and not isgateopen(-1);\nprobe;\nresult = 0;\nresult = 5;\nreturn (result);\nendmodule.\n";
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	ABLModule m;
	REQUIRE(m.init(handle) == ABL_NO_ERR);
	probeDepth = -1;
	m.execute();
	CHECK(m.getStaticData()[1].integer == 1);  // both missing-gate queries read false
	CHECK(m.getStaticData()[0].integer == 5);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
}


namespace {
// A fresh user folder (mixed case and a non-ASCII letter) through MC2_USER_DIR, so a run never writes into the tester's profile.
struct LogDirectory {
	std::filesystem::path root = std::filesystem::temp_directory_path() /
		("MC2-Script-Logs-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())) / std::filesystem::u8path("MixedCase-\xc3\xa9");
	std::string path = [this] { const auto utf8 = root.u8string(); return std::string(reinterpret_cast<const char*>(utf8.c_str())); }();
	mc2::gate::ScopedOverride<"MC2_USER_DIR"> overrideDir{path.c_str()};
	LogDirectory() { std::filesystem::create_directories(root); }
	~LogDirectory() { std::error_code ec; std::filesystem::remove_all(root.parent_path(), ec); }
	static std::vector<std::string> files(const std::filesystem::path& dir) {
		std::vector<std::string> names;
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) names.push_back(entry.path().filename().string());
		std::sort(names.begin(), names.end());
		return names;
	}
};

// The engine's create callback: a script file must never reach it (it writes relative to the game folder). Records every name.
std::vector<std::string> engineCreates;
struct EngineCreateProbe {
	EngineCreateProbe() {
		engineCreates.clear();
		ABLFile::createCB = [](void** file, mc2::czstring name) -> long { engineCreates.emplace_back(name); *file = nullptr; return 0; };
		ABLFile::writeStringCB = [](void*, mc2::czstring) -> long { return 0; };
	}
	~EngineCreateProbe() { ABLFile::createCB = nullptr; ABLFile::writeStringCB = nullptr; }
};

long runFileScript(Fixture& fixture, const std::string& name) {
	fixture.sources["m.abl"] = "module m : integer;\nvar\nstatic integer result;\ncode\nresult = fileopen(\"" + name +
		"\");\nfilewrite(result, \"hello\");\nfileclose(result);\nreturn(result);\nendmodule.\n";
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	ABLModule m;
	REQUIRE(m.init(handle) == ABL_NO_ERR);
	m.execute();
	return m.getStaticData()[0].integer;
}
}

TEST_CASE("ABL fileopen/filewrite/fileclose: only a plain name opens, and only in <user>/script-logs")
{
	const std::string names[] = {"plain.txt", R"(..\x)", "../x", R"(C:\x)", "C:x", R"(\\server\x)", "/x", "a:b", "CON", "NUL.txt", "",
		std::string(5000, 'a')};
	LogDirectory directory;
	for (const auto& name : names) {
		Fixture fixture;
		EngineCreateProbe probe;
		CAPTURE(name.substr(0, 16));
		CHECK(runFileScript(fixture, name) == (&name == &names[0] ? 0 : -1));
		CHECK(engineCreates.empty());
		CHECK(fixture.fatal.empty());
	}
	CHECK(LogDirectory::files(directory.root) == std::vector<std::string>{"script-logs"});
	CHECK(LogDirectory::files(directory.root / "script-logs") == std::vector<std::string>{"plain.txt"});
	CHECK(std::filesystem::file_size(directory.root / "script-logs/plain.txt") == 6);  // "hello\n", binary
}

TEST_CASE("ABL script log name check: dots, devices, length")
{
	LogDirectory directory;
	Fixture fixture;
	const char* refused[] = {".", "..", "...", "con.log", "Aux", "com1", "LPT9.txt", "prn.a.b", "a b", "a\tb", "x/", "\xc3\xa9.txt"};
	for (const char* name : refused) {
		CAPTURE(name);
		auto* file = UserFile::getNewFile();
		REQUIRE(file != nullptr);
		CHECK(file->open(name) == -1);
	}
	const std::string longest(64, 'b'), tooLong(65, 'b');
	const char* accepted[] = {".hidden", "COM10", "console.log", "a-b_c.1", longest.c_str()};
	for (const char* name : accepted) {
		CAPTURE(name);
		auto* file = UserFile::getNewFile();
		REQUIRE(file->open(name) == 0);
		file->close();
	}
	CHECK(UserFile::getNewFile()->open(tooLong.c_str()) == -1);
}

TEST_CASE("ABL script log names ending in a dot are refused: Windows would make another file under the name and escape the limit")
{
	LogDirectory directory;
	Fixture fixture;
	for (unsigned i = 0; i < 20; ++i) {
		const std::string name = "f" + std::to_string(i) + (i % 2 ? ".." : ".");
		CAPTURE(name);
		auto* file = UserFile::getNewFile();
		REQUIRE(file != nullptr);
		CHECK(file->open(name.c_str()) == -1);
		file->close();
	}
	for (const char* name : {"x.", ".hidden.", "a.b."}) {
		CAPTURE(name);
		auto* file = UserFile::getNewFile();
		REQUIRE(file != nullptr);
		CHECK(file->open(name) == -1);
		file->close();
	}
	CHECK(LogDirectory::files(directory.root / "script-logs").empty());
}

TEST_CASE("ABL script logs: 8 MB a file, 16 files, and the handle never depends on either")
{
	LogDirectory directory;
	Fixture fixture;
	auto* file = UserFile::getNewFile();
	REQUIRE(file->open("quota.txt") == 0);
	const std::string line(190, 'x');
	for (unsigned i = 0; i < 120000; ++i) file->write(line.c_str());  // 22.9 MB asked for
	file->close();
	const auto size = std::filesystem::file_size(directory.root / "script-logs/quota.txt");
	CHECK(size > 8 * 1024 * 1024 - 200);
	CHECK(size <= 8 * 1024 * 1024);

	// Reopening a name does not use up the budget; 16 distinct names get a file, the 17th gets its handle and no file.
	for (unsigned i = 0; i < 20; ++i) {
		REQUIRE(UserFile::getNewFile()->open("quota.txt") == 0);
		UserFile::files[0]->close();
	}
	for (unsigned i = 1; i < 16; ++i) {
		auto* next = UserFile::getNewFile();
		REQUIRE(next->open(("f" + std::to_string(i) + ".txt").c_str()) == 0);
		next->write("x");
		next->close();
	}
	auto* last = UserFile::getNewFile();
	CHECK(last->open("last.txt") == 0);
	last->write("x");
	last->close();
	const auto written = LogDirectory::files(directory.root / "script-logs");
	CHECK(written.size() == 16);
	CHECK(std::find(written.begin(), written.end(), "last.txt") == written.end());

	// A save load runs setup again: same handles, and the budget starts over (the sink, not the handle, is what is limited).
	UserFile::cleanup();
	UserFile::setup();
	auto* reloaded = UserFile::getNewFile();
	CHECK(reloaded->open("last.txt") == 0);
	reloaded->close();
	CHECK(std::filesystem::exists(directory.root / "script-logs/last.txt"));
}

TEST_CASE("ABL script logs: names that differ only in case are one file, so the 16-file limit holds on a case-sensitive disk")
{
	LogDirectory directory;
	Fixture fixture;
	for (const char* name : {"MiXeD.TXT", "mixed.txt", "MIXED.txt", "mixed.TXT"}) {
		CAPTURE(name);
		auto* file = UserFile::getNewFile();
		REQUIRE(file->open(name) == 0);
		file->write("x");
		file->close();
	}
	CHECK(LogDirectory::files(directory.root / "script-logs") == std::vector<std::string>{"mixed.txt"});
}

namespace {
// A file outside script-logs that a link inside it points at: fileopen must neither empty nor write it.
struct Sentinel {
	std::filesystem::path file;
	explicit Sentinel(std::filesystem::path at) : file(std::move(at)) {
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << "keep";
	}
	std::string text() const { std::ifstream in(file, std::ios::binary); return {std::istreambuf_iterator<char>(in), {}}; }
};

void openWriteClose(const char* name) {
	auto* file = UserFile::getNewFile();
	REQUIRE(file->open(name) == 0);  // the handle never depends on the disk
	file->write("overwritten");
	file->close();
}

// A link to a folder made without privilege: a junction on Windows, a symlink elsewhere. A setup that fails fails the test.
void linkFolder(const std::filesystem::path& target, const std::filesystem::path& link) {
#ifdef PLATFORM_WINDOWS
	const std::wstring command = L"cmd /c mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
	REQUIRE(_wsystem(command.c_str()) == 0);
#else
	std::error_code ec;
	std::filesystem::create_directory_symlink(target, link, ec);
	REQUIRE_FALSE(ec);
#endif
}
}

TEST_CASE("ABL script logs: an old log is replaced by the new text")
{
	LogDirectory directory;
	Fixture fixture;
	for (const char* text : {"first run, longer", "x"}) {
		auto* file = UserFile::getNewFile();
		REQUIRE(file->open("again.txt") == 0);
		file->write(std::string(198, 'a').c_str());
		file->write(text);
		file->close();
	}
	std::ifstream in(directory.root / "script-logs/again.txt", std::ios::binary);
	CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == std::string(198, 'a') + "\nx\n");
}

TEST_CASE("ABL script logs: an open that may have made a file counts toward the 16-file limit even when it is refused")
{
	LogDirectory directory;
	Fixture fixture;
	const Sentinel outside(directory.root / "outside/save.sav");
	std::filesystem::create_directories(directory.root / "script-logs");
	for (unsigned i = 0; i < 16; ++i) {
		std::error_code ec;
		std::filesystem::create_hard_link(outside.file, directory.root / ("script-logs/h" + std::to_string(i) + ".sav"), ec);
		REQUIRE_FALSE(ec);
		openWriteClose(("h" + std::to_string(i) + ".sav").c_str());
	}
	openWriteClose("plain.txt");
	CHECK_FALSE(std::filesystem::exists(directory.root / "script-logs/plain.txt"));
	CHECK(outside.text() == "keep");
}

TEST_CASE("ABL script logs: a hard link in script-logs is never written through or emptied")
{
	LogDirectory directory;
	Fixture fixture;
	const Sentinel outside(directory.root / "outside/campaign.sav");
	std::filesystem::create_directories(directory.root / "script-logs");
	std::error_code ec;
	std::filesystem::create_hard_link(outside.file, directory.root / "script-logs/campaign.sav", ec);
	REQUIRE_FALSE(ec);
	openWriteClose("campaign.sav");
	CHECK(outside.text() == "keep");
}

TEST_CASE("ABL script logs: a linked leaf (a junction on Windows, a file symlink elsewhere) or a linked script-logs folder never reaches what is behind it")
{
	LogDirectory directory;
	Fixture fixture;
	std::filesystem::create_directories(directory.root / "script-logs");
#ifdef PLATFORM_WINDOWS
	// A file symlink needs a privilege on Windows, so the leaf here is a junction (refused as a directory); a followed file link
	// would still fail the final-path check, which the retargeted-parent case covers.
	const Sentinel leafTarget(directory.root / "outside/leaf.sav/inside.sav");
	linkFolder(leafTarget.file.parent_path(), directory.root / "script-logs/leaf.sav");
#else
	const Sentinel leafTarget(directory.root / "outside/leaf.sav");
	std::error_code ec;
	std::filesystem::create_symlink(leafTarget.file, directory.root / "script-logs/leaf.sav", ec);
	REQUIRE_FALSE(ec);
#endif
	openWriteClose("leaf.sav");
	CHECK(leafTarget.text() == "keep");
	CHECK(LogDirectory::files(leafTarget.file.parent_path()) == std::vector<std::string>{leafTarget.file.filename().string()});

	const Sentinel folderTarget(directory.root / "elsewhere/campaign.sav");
	std::filesystem::remove_all(directory.root / "script-logs");
	linkFolder(folderTarget.file.parent_path(), directory.root / "script-logs");
	openWriteClose("campaign.sav");
	openWriteClose("fresh.txt");
	CHECK(folderTarget.text() == "keep");
	CHECK(LogDirectory::files(folderTarget.file.parent_path()) == std::vector<std::string>{"campaign.sav"});
}

TEST_CASE("ABL script logs: script-logs swapped for a link between the folder and the file open never reaches the file behind it")
{
	LogDirectory directory;
	Fixture fixture;
	static const Sentinel* target = nullptr;
	static const LogDirectory* logs = nullptr;
	static int swaps = 0;
	const Sentinel outside(directory.root / "elsewhere/campaign.sav");
	std::filesystem::create_directories(directory.root / "script-logs");
	target = &outside;
	logs = &directory;
	swaps = 0;
	ABLi_scriptLogBetweenOpens = [] {
		++swaps;
		std::error_code ec;
		std::filesystem::rename(logs->root / "script-logs", logs->root / "script-logs-old", ec);
#ifdef PLATFORM_WINDOWS
		// The open folder handle does not share delete, so Windows refuses the swap itself.
		CHECK(ec);
		if (!ec) linkFolder(target->file.parent_path(), logs->root / "script-logs");
#else
		REQUIRE_FALSE(ec);
		linkFolder(target->file.parent_path(), logs->root / "script-logs");
#endif
	};
	openWriteClose("campaign.sav");
	ABLi_scriptLogBetweenOpens = nullptr;
	CHECK(swaps == 1);
	CHECK(outside.text() == "keep");
	CHECK(LogDirectory::files(outside.file.parent_path()) == std::vector<std::string>{"campaign.sav"});
}

TEST_CASE("ABL script logs: a linked user folder retargeted between the folder and the file open never reaches the file behind it")
{
	LogDirectory directory;
	Fixture fixture;
	static const LogDirectory* logs = nullptr;
	static int swaps = 0;
	// The user folder is a link (a junction on Windows) to first/; between the opens it is pointed at second/, whose
	// script-logs/campaign.sav must keep its bytes. Windows lets the link go (the held handle is on first/script-logs) and the
	// final-path check refuses the file; elsewhere openat stays in the held folder.
	std::filesystem::create_directories(directory.root / "first/script-logs");
	const Sentinel outside(directory.root / "second/script-logs/campaign.sav");
	linkFolder(directory.root / "first", directory.root / "user");
	const auto user = (directory.root / "user").u8string();
	mc2::gate::ScopedOverride<"MC2_USER_DIR"> overrideDir{reinterpret_cast<const char*>(user.c_str())};
	logs = &directory;
	swaps = 0;
	ABLi_scriptLogBetweenOpens = [] {
		++swaps;
		std::error_code ec;
		std::filesystem::remove(logs->root / "user", ec);
		REQUIRE_FALSE(ec);
		linkFolder(logs->root / "second", logs->root / "user");
	};
	openWriteClose("campaign.sav");
	ABLi_scriptLogBetweenOpens = nullptr;
	CHECK(swaps == 1);
	CHECK(outside.text() == "keep");
	CHECK(LogDirectory::files(outside.file.parent_path()) == std::vector<std::string>{"campaign.sav"});
}

TEST_CASE("ABL script logs: the script-logs link of a save removed right after the file open never lets the save be emptied")
{
	LogDirectory directory;
	Fixture fixture;
	static const LogDirectory* logs = nullptr;
	static int removals = 0;
	const Sentinel outside(directory.root / "outside/campaign.sav");
	std::filesystem::create_directories(directory.root / "script-logs");
	std::error_code ec;
	std::filesystem::create_hard_link(outside.file, directory.root / "script-logs/campaign.sav", ec);
	REQUIRE_FALSE(ec);
	logs = &directory;
	removals = 0;
	// Removing the inside link leaves the save with one link, so a link count checked after the open would pass it.
	ABLi_scriptLogAfterFileOpen = [] {
		++removals;
		std::error_code removed;
		std::filesystem::remove(logs->root / "script-logs/campaign.sav", removed);
#ifdef PLATFORM_WINDOWS
		CHECK(removed);  // the open handle shares no delete
#else
		CHECK_FALSE(removed);
#endif
	};
	openWriteClose("campaign.sav");
	ABLi_scriptLogAfterFileOpen = nullptr;
	CHECK(removals == 1);
	CHECK(outside.text() == "keep");
	// Nothing is left under another name (POSIX: the new file was renamed onto the name).
	CHECK(LogDirectory::files(directory.root / "script-logs") == std::vector<std::string>{"campaign.sav"});
#ifndef PLATFORM_WINDOWS
	std::ifstream in(directory.root / "script-logs/campaign.sav", std::ios::binary);
	CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "overwritten\n");
#endif
}

namespace {
void g06Arguments() {
    ++calls;
    CHECK(ABLi_popInteger() == -1);
    CHECK(ABLi_popInteger() == INT32_MAX);
    CHECK(ABLi_popInteger() == INT32_MIN);
}
void g06Peek() {
    ++calls;
    CHECK(ABLi_peekInteger() == -23);
    const auto top = g_ablExec->tos;
    ABLi_pokeInteger(71);
    CHECK(g_ablExec->tos == top);
}
}
TEST_CASE("g06 host integer argument ordering and extremes") {
    Fixture fixture;
    ABLi_addFunction("probe", false, nullptr, "i", probe);
    ABLi_addFunction("arguments", false, "iii", nullptr, g06Arguments);
    // The scanner accumulates literals in float; form exact extremes with integer arithmetic.
    CHECK(run(fixture, "arguments(-1, 32767 * 65536 + 65535, -32767 * 65536 - 65536);") == 5);
    CHECK(fixture.fatal.empty());
}
TEST_CASE("g06 peek and poke keep the slot and return the replacement") {
    Fixture fixture;
    ABLi_addFunction("replace", false, "i", "i", g06Peek);
    fixture.sources["m.abl"] = "module m : integer;\nvar static integer result;\ncode\nresult = replace(-23);\nreturn(result);\nendmodule.\n";
    const auto handle = ABLi_preProcess("m.abl");
    REQUIRE(handle >= 0);
    ABLModule m;
    REQUIRE(m.init(handle) == ABL_NO_ERR);
    calls = 0;
    m.execute();
    CHECK(calls == 1);
    CHECK(m.getStaticData()[0].integer == 71);
}
TEST_CASE("g06 registration accepts null and twenty parameter codes and rejects unknown codes") {
    Fixture fixture;
    ABLi_addFunction("empty", false, nullptr, nullptr, pushesNothing);
    ABLi_addFunction("twenty", false, "iiiiiiiiiiiiiiiiiiii", nullptr, pushesNothing);
    CHECK(fixture.fatal.empty());
    ABLi_addFunction("badparam", false, "z", nullptr, pushesNothing);
    CHECK_FALSE(fixture.fatal.empty());
    fixture.fatal.clear();
    ABLi_addFunction("badreturn", false, nullptr, "z", pushesNothing);
    CHECK_FALSE(fixture.fatal.empty());
}

namespace {
void g06PopReference() { ++calls; *ABLi_popIntegerPtr() = -31; }
void g06PeekReference() { ++calls; *ABLi_peekIntegerPtr() = 92; ABLi_pokeInteger(0); }
}
TEST_CASE("g06 integer pointers modify script storage") {
    Fixture fixture;
    ABLi_addFunction("popref", false, "I", nullptr, g06PopReference);
    ABLi_addFunction("peekref", false, "I", "i", g06PeekReference);
    fixture.sources["m.abl"] = "module m;\nvar static integer[1] a;\nstatic integer first;\nstatic integer second;\ncode\n"
        "popref(a);\nfirst = a[0];\npeekref(a);\nsecond = a[0];\nendmodule.\n";
    const auto handle = ABLi_preProcess("m.abl");
    REQUIRE(handle >= 0);
    ABLModule m;
    REQUIRE(m.init(handle) == ABL_NO_ERR);
    calls = 0;
    m.execute();
    CHECK(calls == 2);
    CHECK(m.getStaticData()[1].integer == -31);
    CHECK(m.getStaticData()[2].integer == 92);
}

// Faulty scripts: each one is stopped or refused, and the game goes on.
TEST_CASE("faulty ABL scripts end cleanly") {
    // Runs the script (twice); the value of its first static integer, or -1 when the compile refuses it.
    int result = 0;   // what the module returned
    const auto play = [&](std::string text, int runs = 2) {
        Fixture fixture;
        fixture.sources["m.abl"] = std::move(text);
        const int handle = ABLi_preProcess("m.abl");
        if (handle < 0) return -1;
        ABLModule m;
        REQUIRE(m.init(handle) == ABL_NO_ERR);
        for (int run = 0; run < runs; ++run) m.execute();
        result = m.getInteger();
        return static_cast<int>(m.getStaticData()[0].integer);
    };
    const auto body = [](const std::string& code) { return "module m;\nvar static integer a;\nstatic integer i;\nstatic integer[4] list;\ncode\n" + code + "\nendmodule.\n"; };
    CHECK(play(body("a = 16777217;")) == 16777217);
    CHECK(play(body("a = 4278190080;")) == static_cast<int>(0xFF000000u));   // a colour in the stock scripts of missions 8, 17, 18
    CHECK(play(body("i = (-32768) * 65536; a = i mod (-1) + 7;")) == 7);
    CHECK(play(body("i = (-32768) * 65536; a = i / (-1);")) == 0);
    CHECK(play(body("if (\"east\" == \"west\") then a = 1; endif;")) == 0);
    CHECK(play(body("if (\"east\" <> \"east\") then a = 1; endif;")) == 0);
    CHECK(play(body("while (1 == 1) do i = 1; endwhile;\na = 5;")) == 5);
    CHECK(play(body("repeat i = 1; until (1 == 2);\na = 6;")) == 6);
    CHECK(play(body("for i = 1 to 2147483000 do a = 1; endfor;\na = 7;")) == 7);
    CHECK(play(body("i = 4;\nlist[i] = 8;\ni = -1;\na = list[0] + list[i];")) == 16);
    CHECK(play("module m;\nvar static integer a;\nfunction f;\ncode\nf;\nendfunction;\ncode\na = 3;\nf;\na = 4;\nendmodule.\n") == 3);
    CHECK(result == 0);   // 1 from a mission brain would mean "mission lost"
    // Good first run, then five failing ones: the last good result stays and the script is not switched off.
    CHECK(play("module m : integer;\nvar static integer a;\nfunction f;\ncode\nf;\nendfunction;\ncode\na = a + 1;\nif (a > 1) then\nf;\nendif;\nreturn (7);\nendmodule.\n", 6) == 6);
    CHECK(result == 7);

    const std::string fsm = "fsm m : integer;\nvar static integer a;\n";
    CHECK(play(fsm + "state done;\ncode\na = a + 2;\nendstate;\nstate start;\ncode\nif (a == 0) then trans done; a = 1; endif;\nendstate;\nendfsm.\n", 1) == 3);   // the rest of the block runs, then the new state
    CHECK(play(fsm + "function f;\ncode\nif (a == 0 and 1 == 1) then trans done; a = 1; endif;\nendfunction;\nstate done;\ncode\na = a + 2;\nendstate;\nstate start;\ncode\nf;\nendstate;\nendfsm.\n", 1) == 3);
    CHECK(play(fsm + "state start;\ncode\na = a + 1;\ntransback;\nendstate;\nendfsm.\n") == 2);
    CHECK(play(fsm + "state start;\ncode\na = a + 1;\ntrans nowhere;\nendstate;\nendfsm.\n") == 2);
    CHECK(play(fsm + "state first;\ncode\na = 1;\nendstate;\nendfsm.\n") == 0);
    const auto states = [&](int count) {
        std::string text = fsm;
        for (int s = 1; s < count; ++s) text += "state s" + std::to_string(s) + ";\ncode\na = " + std::to_string(s) + ";\nendstate;\n";
        return text + "state start;\ncode\ntrans s" + std::to_string(count - 1) + ";\nendstate;\nendfsm.\n";
    };
    CHECK(play(states(12)) == 11);
    CHECK(play(states(127)) == 126);
    CHECK(play(states(128)) == -1);

    std::string open = "a = \"";
    for (int line = 0; line < 100; ++line) open += std::string(99, 'x') + '\n';
    CHECK(play(body(open)) == -1);
    CHECK(play(body("a = " + std::string(200, '(') + "9" + std::string(200, ')') + ";")) == 9);
    CHECK(play(body("a = " + std::string(300, '(') + "9" + std::string(300, ')') + ";")) == -1);
    CHECK(play("module m;\nvar static integer a;\nstatic integer[10000000] list;\ncode\na = 1;\nendmodule.\n") == -1);
}

TEST_CASE("ABL nested includes preserve quoted text and empty strings") {
	Fixture fixture;
	fixture.sources["m.abl"] = "module m;\nvar static char[16] a;\nstatic char[16] b;\ncode\n#include_ \"sub/a.abi\"\nendmodule.\n";
	fixture.sources["sub/a.abi"] = "#include_ \"b.abi\"\n";
	fixture.sources["sub/b.abi"] = "a = \"#2//ok\";\nb = \"before\";\nb = \"\";\n";
	ABLModule m;
	REQUIRE(m.init(ABLi_preProcess("m.abl")) == ABL_NO_ERR);
	m.execute();
	CHECK(std::strcmp(m.getStaticData()[0].address, "#2//ok") == 0);
	CHECK(m.getStaticData()[1].address[0] == '\0');
}
TEST_CASE("ABL nested builtins preserve completed orders and state names") {
	Fixture fixture;
	calls = 0;
	ABLi_addFunction("testorder", true, "b", "i", [] {
		ABLi_popBoolean();
		if (!ABLi_getSkipOrder()) ++calls;
		ABLi_pushInteger(1);
	});
	fixture.sources["m.abl"] = "fsm m : integer;\nvar static char[16] label;\nstatic integer h;\nstate start;\ncode\n"
		"label = \"Start\";\nh = getstatehandle(label);\ntestorder(getflag(1,1));\nendstate;\nendfsm.\n";
	ABLModule m;
	REQUIRE(m.init(ABLi_preProcess("m.abl")) == ABL_NO_ERR);
	m.execute();
	m.execute();
	CHECK(calls == 1);
	CHECK(m.getStaticData()[1].integer > 0);
	CHECK(std::strcmp(m.getStaticData()[0].address, "Start") == 0);
}

TEST_CASE("ABL string literals that match named symbols stay literals") {
	Fixture fixture;
	fixture.sources["m.abl"] = "module m;\nconst other = \"named\";\ntype tag = char[16];\nvar\nstatic char[16] a;\nstatic char[16] b;\nstatic char[16] c;\nstatic char[16] label;\ncode\na = \"label\";\na = \"label\";\nb = \"tag\";\nb = \"tag\";\nc = \"other\";\nc = \"other\";\nlabel = \"value\";\nendmodule.\n";
	ABLModule m;
	REQUIRE(m.init(ABLi_preProcess("m.abl")) == ABL_NO_ERR);
	m.execute();
	const char* expected[] = {"label", "tag", "other", "value"};
	for (int i = 0; i < 4; ++i) CHECK(std::strcmp(static_cast<const char*>(m.getStaticData()[i].address), expected[i]) == 0);
	CHECK(fixture.fatal.empty());
}
TEST_CASE("ABL builtin stack balance: the unit steering functions push what their signatures say and refuse an unknown unit")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	ABLi_addFunction("tbok", false, nullptr, "i", wellFormed);
	addUnitSteeringFunctions();
	GameObjectPtr savedObject = CurObject;
	CurObject = nullptr;
	// No unit: the damage reads 0, the six setters refuse (-1) and the two orders fail (0).
	std::string calls = "tbok;\nrefused = getunitdamage(-1) + getunitdmgpts(-1) + setunitattackrate(-1, 0) + setunitgunnery(-1, 5)"
		" + setunitautotarget(-1, true) + setunitattackradius(-1, 1.0) + setunittargetpriority(-1, 0, 0, 0, 0, 0)"
		" + setunitsensorvisible(-1, true) + orderunitturnto(-1, 1.0) + orderunitshootpoint(-1, spot);";
	fixture.sources["m.abl"] = module(calls.c_str());
	fixture.sources["m.abl"].replace(fixture.sources["m.abl"].find("integer[3] local"), 16, "real[3] spot");
	fixture.sources["m.abl"].replace(fixture.sources["m.abl"].find("static boolean again"), 20, "static integer refused");
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	ABLModule m;
	REQUIRE(m.init(handle) == ABL_NO_ERR);
	probeDepth = -1;
	m.execute();
	CHECK(m.getStaticData()[0].integer == 5);
	CHECK(m.getStaticData()[1].integer == -6);
	CHECK(probeDepth == kFrameDepth);
	CHECK(fixture.fatal.empty());
	CurObject = savedObject;
}

namespace {
struct SteeredMech : BattleMech {
	void attach(MechWarrior& warrior) { pilot = &warrior; watchID = 1; setExists(true); }
};
// The pilot finds its vehicle by watch id (MechWarrior::getVehicle).
struct Watches : GameObjectManager {
	GameObject* entries[2]{};
	Watches() { watchList = entries; nextWatchID = 2; collisionSystem = nullptr; moverLineOfSightTable = nullptr; }
};

struct SquadPilot : MechWarrior {
	void report(unsigned id) { lastTargetWID = id; }
	void hit(unsigned id, float age) {
		numAttackers = 1;
		attackers[0].WID = id;
		attackers[0].lastTime = scenarioTime - age;
	}
};

struct SquadUnit : BattleMech {
	Team* side = nullptr;
	Team* getTeam() override { return side; }
	float distanceFrom(glm::vec3 goal) override { return goal.x; }
	long getContacts(int* list, int, int) override { list[0] = 3; list[1] = 4; return 2; }
	void bind(Team& team, float distance, MechWarrior* brain) {
		side = &team;
		pilot = brain;
		position.x = distance;
		numWeapons = 1;
		objectClass = BATTLEMECH;
		setExists(true);
	}
};

struct SquadRoster : Watches {
	SquadRoster() {
		maxMechs = 4;
		maxVehicles = 0;
		objList = entities.reset(5);
		watchList = objList;
		nextWatchID = 5;
	}
	void add(int i, SquadUnit& unit) {
		objList[i] = &unit;
		forcePartId(&unit, 700 + i);
	}
};
}

TEST_CASE("ABL squad focus follows a peer but a shared alert picks the nearest contact") {
	Fixture fixture;
	ABLi_addFunction("findgroupcontact", false, "iriIiib", "i", execFindGroupContact);
	fixture.sources["m.abl"] =
		"module m : integer;\nvar\neternal integer[4] roster;\nstatic integer focus;\nstatic integer alert;\n"
		"static integer outside;\nstatic integer missing;\ncode\nroster[1] = 701; roster[2] = 702;\n"
		"focus = findgroupcontact(701, 200.0, 2, roster, 1, 2, true);\n"
		"alert = findgroupcontact(701, 200.0, 2, roster, 1, 2, false);\n"
		"outside = findgroupcontact(701, 50.0, 2, roster, 1, 2, true);\n"
		"missing = findgroupcontact(701, 200.0, 2, roster, 3, 2, true);\nreturn (0);\nendmodule.\n";
	ABLModule m;
	REQUIRE(m.init(ABLi_preProcess("m.abl")) == ABL_NO_ERR);
	const bool init = std::exchange(GameObject::initialize, true);
	const auto icon = std::exchange(Mover::holdFireIconHandle, 1ul);
	SquadRoster objects;
	auto* previous = std::exchange(ObjectManager, &objects);
	Team allies, foes;
	allies.id = 0;
	foes.id = 1;
	const char relation = std::exchange(Team::relations[0][1], RELATION_ENEMY);
	SquadPilot pilot;
	SquadUnit units[4];
	for (int i = 0; i < 4; ++i) {
		units[i].bind(i < 2 ? allies : foes, i == 2 ? 25.0f : 100.0f, i == 1 ? &pilot : nullptr);
		objects.add(i + 1, units[i]);
	}
	pilot.report(4);
	m.execute();
	CHECK(m.getStaticData()[0].integer == 704);
	CHECK(m.getStaticData()[1].integer == 703);
	CHECK(m.getStaticData()[2].integer == -1);
	CHECK(m.getStaticData()[3].integer == -1);
	pilot.report(0);
	pilot.hit(4, 1.0f);
	m.execute();
	CHECK(m.getStaticData()[0].integer == 704);
	pilot.hit(4, 6.0f);
	m.execute();
	CHECK(m.getStaticData()[0].integer == -1);
	pilot.report(4);
	units[1].side = &foes;
	m.execute();
	CHECK(m.getStaticData()[0].integer == -1);
	CHECK(m.getStaticData()[1].integer == -1);
	CHECK(fixture.fatal.empty());
	Team::relations[0][1] = relation;
	ObjectManager = previous;
	Mover::holdFireIconHandle = icon;
	GameObject::initialize = init;
}

TEST_CASE("ABL builtin stack balance: the unit steering functions read and set one mech and its pilot")
{
	Fixture fixture;
	ABLi_addFunction("probe", false, nullptr, "i", probe);
	addUnitSteeringFunctions();
	const bool previousInitialize = std::exchange(GameObject::initialize, true);
	const unsigned long previousIcon = std::exchange(Mover::holdFireIconHandle, 1ul);	// no texture load in the mover's init
	Watches objects;
	GameObjectManager* const previousObjects = std::exchange(ObjectManager, &objects);
	MechWarrior pilot;
	SteeredMech mech;
	objects.entries[1] = &mech;
	mech.attach(pilot);
	pilot.setVehicle(&mech);
	// one body location of 10 structure, intact, under 10 armor of which none is left: half its armor and structure is lost
	mech.numBodyLocations = mech.numArmorLocations = 1;
	mech.body[0].damageState = IS_DAMAGE_NONE;
	mech.body[0].maxInternalStructure = mech.body[0].curInternalStructure = 10;
	mech.armor[0].maxArmor = 10;
	mech.armor[0].curArmor = 0;
	mech.setFlag(OBJECT_FLAG_SENSOR, true);
	mech.setRotation(90.0f);
	CHECK(pilot.getSituationFireOdds() == -1.0f);	// the defaults every stock unit keeps
	CHECK_FALSE(pilot.getSituationUponFireOnly());
	CHECK_FALSE(mech.hasNullSignature());
	GameObjectPtr savedObject = CurObject;
	CurObject = &mech;
	fixture.sources["m.abl"] = "module m : integer;\nvar\nstatic integer damage;\nstatic integer points;\nstatic integer set;\n"
		"static integer turned;\nreal[3] spot;\ncode\ndamage = getunitdamage(-1);\npoints = getunitdmgpts(-1);\n"
		"set = setunitattackrate(-1, 25) + setunitgunnery(-1, 140) + setunitautotarget(-1, false) + setunitattackradius(-1, 250.0)"
		" + setunittargetpriority(-1, 0, 2, 7, 500, 0) + setunitsensorvisible(-1, false);\nturned = orderunitturnto(-1, 90.0);\n"
		"probe;\nreturn (0);\nendmodule.\n";
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	ABLModule m;
	REQUIRE(m.init(handle) == ABL_NO_ERR);
	m.execute();
	CurObject = savedObject;
	CHECK(m.getStaticData()[0].integer == 50);
	CHECK(m.getStaticData()[1].integer == 10);
	CHECK(m.getStaticData()[2].integer == 0);
	CHECK(m.getStaticData()[3].integer == TACORDER_SUCCESS);	// a unit at rotation 90 already faces heading 90: the turn is done
	CHECK(pilot.getSituationFireOdds() == 25.0f);
	CHECK(pilot.getSkill(MWS_GUNNERY) == 100);
	CHECK(pilot.getSituationUponFireOnly());
	CHECK(pilot.getAttackRadius() == 250.0f);
	CHECK(mech.hasNullSignature());	// no sensor shows it...
	CHECK(mech.getFlag(OBJECT_FLAG_SENSOR));	// ...but the visual check, which this flag gates too, still runs
	CHECK(fixture.fatal.empty());

	TacticalOrder order;
	order.init(ORDER_ORIGIN_COMMANDER, TACTICAL_ORDER_ATTACK_POINT);
	CHECK_FALSE(isTurnOrder(order));	// every stock attack-point order starts as ATTACK_TO_DESTROY
	order.attackParams.type = ATTACK_NONE;
	CHECK(isTurnOrder(order));
	objects.entries[1] = nullptr;
	ObjectManager = previousObjects;
	Mover::holdFireIconHandle = previousIcon;
	GameObject::initialize = previousInitialize;
}

namespace {
template<class Base, class Type> struct Durable : Base {
	Type type;
	Durable() { this->damage = 50.0f; }
	ObjectTypePtr getObjectType() override { return &type; }
};
struct DurableGateType : GateType { DurableGateType() { dmgLevel = 200; } };
struct DurableTurretType : TurretType { DurableTurretType() { damageLevel = 200.0f; } };
}
TEST_CASE("ABL builtin stack balance: getobjectmaxdmg returns the type's durability, not the damage taken")
{
	Fixture fixture;
	ABLi_addFunction("getobjectmaxdmg", false, "i", "i", execGetObjectMaxDmg);
	const bool previousInitialize = std::exchange(GameObject::initialize, true);	// on the stack: no zero-filled heap block
	Durable<TerrainObject, TerrainObjectType> terrain;
	Durable<Turret, DurableTurretType> turret;
	Durable<Gate, DurableGateType> gate;
	terrain.type.damageLevel = 200.0f;
	turret.objectClass = TURRET;
	gate.objectClass = GATE;
	GameObjectPtr savedObject = CurObject;
	fixture.sources["m.abl"] = "module m : integer;\nvar\nstatic integer maxdmg;\ncode\nmaxdmg = getobjectmaxdmg(-1);\nreturn (0);\nendmodule.\n";
	const int handle = ABLi_preProcess("m.abl");
	REQUIRE(handle >= 0);
	for (GameObjectPtr object : {static_cast<GameObjectPtr>(&terrain), static_cast<GameObjectPtr>(&turret), static_cast<GameObjectPtr>(&gate)}) {
		CurObject = object;
		ABLModule m;
		REQUIRE(m.init(handle) == ABL_NO_ERR);
		m.execute();
		CHECK(m.getStaticData()[0].integer == 200);	// main read the 50 taken, or the type read as a TerrainObjectType
	}
	CurObject = savedObject;
	GameObject::initialize = previousInitialize;
	CHECK(fixture.fatal.empty());
}

// setbrain gave the unit only the name; an unknown name keeps the old brain; a brain that names its own unit is swapped after it
// returns, never freed while it runs.
TEST_CASE("ABL setbrain: the unit runs the named brain, an unknown name keeps the old one, a self-swap waits for the return")
{
	Fixture fixture;
	ABLi_addFunction("setbrain", false, "iC", nullptr, execSetBrainFixed);
	const std::string savedPath = warriorPath;
	warriorPath[0] = '\0';
	fixture.sources["a.abl"] = "module a;\nvar static integer n;\ncode\nn = n + 1;\nsetbrain(-1, \"b\");\nendmodule.\n";
	fixture.sources["b.abl"] = "module b;\nvar static integer n;\ncode\nn = n + 10;\nendmodule.\n";
	fixture.sources["boss.abl"] = "module boss;\nvar static integer n;\ncode\nsetbrain(-1, \"zzz\");\nsetbrain(-1, \"b\");\nendmodule.\n";
	const int a = ABLi_preProcess("a.abl");
	const int b = ABLi_preProcess("b.abl");
	const int boss = ABLi_preProcess("boss.abl");
	REQUIRE(a >= 0);
	REQUIRE(b >= 0);
	REQUIRE(boss >= 0);

	const bool previousInitialize = std::exchange(GameObject::initialize, true);
	const unsigned long previousIcon = std::exchange(Mover::holdFireIconHandle, 1ul);
	Watches objects;
	GameObjectManager* const previousObjects = std::exchange(ObjectManager, &objects);
	MechWarrior pilot;
	SteeredMech mech;
	objects.entries[1] = &mech;
	mech.attach(pilot);
	pilot.setVehicle(&mech);
	GameObjectPtr savedObject = CurObject;
	CurObject = &mech;

	// own brain a asks for b: the running module stays, the swap is queued
	REQUIRE(pilot.setBrain(a) == ABL_NO_ERR);
	ABLModulePtr first = pilot.getBrain();
	{
		MechWarrior::BrainRun running(pilot);   // the brain (or an alarm of it) runs
		first->execute();
		CHECK(pilot.getBrain() == first);
		CHECK(pilot.pendingBrainHandle == b);
	}
	CHECK(pilot.pendingBrainHandle == -1);   // swapped when the outermost run returned
	REQUIRE(pilot.getBrain() != nullptr);
	CHECK(pilot.getBrain()->getHandle() == b);

	// a library (CurModule is not the brain) asks while the brain runs: queued, swapped after the outermost of two nested runs
	ABLModule script;
	REQUIRE(pilot.setBrain(a) == ABL_NO_ERR);   // a brain other than the asked-for b, so the swap can be seen
	REQUIRE(script.init(boss) == ABL_NO_ERR);
	{
		MechWarrior::BrainRun outer(pilot);
		{
			MechWarrior::BrainRun alarm(pilot);
			script.execute();
			CHECK(pilot.pendingBrainHandle == b);
		}
		CHECK(pilot.pendingBrainHandle == b);
		CHECK(pilot.getBrain()->getHandle() == a);   // still the running brain
	}
	CHECK(pilot.pendingBrainHandle == -1);
	CHECK(pilot.getBrain()->getHandle() == b);

	// no brain runs: the mission script names an unknown brain, then b: the unit runs b at once
	script.execute();
	CHECK(std::strcmp(pilot.getBrainString(), "b") == 0);
	REQUIRE(pilot.getBrain() != nullptr);
	pilot.getBrain()->execute();
	CHECK(pilot.getBrain()->getStaticData()[0].integer == 10);

	CurObject = savedObject;
	objects.entries[1] = nullptr;
	ObjectManager = previousObjects;
	Mover::holdFireIconHandle = previousIcon;
	GameObject::initialize = previousInitialize;
	std::strcpy(warriorPath, savedPath.c_str());
}

// A `*` argument takes an integer or a real; the body read the real member of an integer (300 became 4.2e-43).
TEST_CASE("ABL integer-or-real arguments: setglobalvalue stores 300 for 300 and for 300.0")
{
	Fixture fixture;
	ABLi_addFunction("setglobalvalue", false, "i*", nullptr, execSetGlobalValue);
	const float saved = globalMissionValues[3];
	for (const auto& [call, expected] : {std::pair{"setglobalvalue(3, 300);", 300.0f}, std::pair{"setglobalvalue(3, 250.0);", 250.0f}}) {
		fixture.sources["m.abl"] = std::string("module m;\ncode\n") + call + "\nendmodule.\n";
		ABLModule m;
		REQUIRE(m.init(ABLi_preProcess("m.abl")) == ABL_NO_ERR);
		m.execute();
		CHECK(globalMissionValues[3] == expected);
	}
	globalMissionValues[3] = saved;
}

// The script command page lists every command the game registers (read from the source text: ablmc2.cpp does not link into this program).
TEST_CASE("ABL command page: the names between the markers are the names in the registration table")
{
	auto slurp = [](const char* path) {
		std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / path, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	};
	auto names = [](const std::string& text, const std::regex& form) {
		std::vector<std::string> found;
		for (std::sregex_iterator it(text.begin(), text.end(), form), none; it != none; ++it)
			found.push_back((*it)[1]);
		std::sort(found.begin(), found.end());
		return found;
	};
	const std::string page = slurp("docs/modding/abl-script-functions.md");
	const size_t from = page.find("<!-- script-commands:begin -->"), to = page.find("<!-- script-commands:end -->");
	REQUIRE(from != std::string::npos);
	REQUIRE(to > from);
	const auto listed = names(page.substr(from, to - from), std::regex("\n\\| `([^`]+)` \\|"));
	const auto registered = names(slurp("code/ablmc2.cpp"), std::regex("(?:ABLi_addFunction|mc2x)\\(\"([^\"]+)\""));
	REQUIRE(registered.size() > 300);
	INFO("run MC2_LOG=1 mc2.exe --dump-script-commands > rows.txt in an installed game and paste the lines that begin with a bar between the markers");
	CHECK(listed == registered);
}

// A direct call runs a host function without a script, refuses a wrong argument before the body runs, and leaves a running module alone.
TEST_CASE("ABL direct call runs a host function without a script and refuses a wrong argument before calling it")
{
	Fixture fixture;
	static int directCalls = 0;
	static int nested = -1;
	directCalls = 0;
	ABLi_addFunction("tsadd", false, "ir", "r", [] { ++directCalls; const int a = ABLi_popInteger(); ABLi_pushReal(static_cast<float>(a) + ABLi_popReal()); });
	ABLi_addFunction("tsdouble", false, "i", "i", [] { ABLi_pokeInteger(ABLi_peekInteger() * 2); });
	ABLi_addFunction("tsouter", false, nullptr, "i", [] {
		abl::DirectArg in[1];
		in[0].integer = 3;
		abl::DirectResult inner;
		nested = abl::callBuiltin(abl::builtinKey("tsdouble"), in, inner) == nullptr ? inner.integer : -1;
		ABLi_pushInteger(7);
	});
	abl::DirectArg args[2];
	args[0].integer = 2;
	args[1].kind = abl::DirectArg::Real; args[1].real = 0.5f;
	abl::DirectResult result;
	CHECK(abl::callBuiltin(abl::builtinKey("TsAdd"), args, result) == nullptr);
	CHECK((result.type == 'r' && result.real == 2.5f && directCalls == 1));
	CHECK(abl::callBuiltin(abl::builtinKey("tsdouble"), std::span(args, 1), result) == nullptr);
	CHECK((result.type == 'i' && result.integer == 4));
	args[1].kind = abl::DirectArg::Integer;
	CHECK(abl::callBuiltin(abl::builtinKey("tsadd"), args, result) != nullptr);
	CHECK((result.badArgument == 2 && directCalls == 1));
	CHECK(abl::callBuiltin(abl::builtinKey("tsadd"), std::span(args, 1), result) != nullptr);
	CHECK(directCalls == 1);
	CHECK(abl::builtinKey("nosuch") == -1);
	CHECK(abl::builtinKey("abs") == -1);
	for (const char* routine : {"getcurrentstatehandle", "getmodule", "getfunctionhandle", "resetorders", "getflag", "setstate"}) {
		CHECK(abl::builtinKey(routine) == -1);
		long key = -1;
		for (long k = 0; k < NumStandardFunctions; ++k)
			if (std::strcmp(FunctionInfoTable[k].name, routine) == 0) key = k;
		REQUIRE(key >= 0);
		CHECK(abl::callBuiltin(key, args, result) != nullptr);
		char letters[MAX_FUNCTION_PARAMS + 1];
		char returns;
		CHECK(!abl::builtinSignature(key, letters, returns));
	}
	// A `?` parameter still refuses an empty array and a Boolean beyond 0 and 1, before the body runs.
	ABLi_addFunction("tsany", false, "?", nullptr, [] { ++directCalls; ABLStackItem item; ABLi_popAnything(&item); });
	abl::DirectArg any[1];
	any[0].kind = abl::DirectArg::Integers;
	CHECK(abl::callBuiltin(abl::builtinKey("tsany"), any, result) != nullptr);
	any[0].kind = abl::DirectArg::Boolean; any[0].integer = 2;
	CHECK(abl::callBuiltin(abl::builtinKey("tsany"), any, result) != nullptr);
	CHECK(directCalls == 1);

	// Called from inside a host function that a module runs: the module's own result and stack are unchanged.
	fixture.sources["m.abl"] = "module m : integer;\nvar\nstatic integer result;\ncode\nresult = tsouter;\nreturn (result);\nendmodule.\n";
	ABLModule m;
	REQUIRE(m.init(ABLi_preProcess("m.abl")) == ABL_NO_ERR);
	m.execute();
	CHECK(nested == 6);
	CHECK(m.getStaticData()[0].integer == 7);
}
