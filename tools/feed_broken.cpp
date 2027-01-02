// mc2_feed_broken: feeds damaged copies of real game files to our file readers and keeps every input that crashes or hangs one.
// A test tool for our own readers: it only reads, writes nothing but its findings, and is never part of a release.
// Build: ninja mc2_feed_broken (not in "all"). Run at low priority, one process:
//   mc2_feed_broken <folder with good files> <folder for findings> [--seconds 110] [--seed 1] [--reader fit|pak|json|fx|abl|save|csv|zip|tga|cfg|all]
//   mc2_feed_broken --replay <finding file> --reader <name>      (runs one kept input again, for the fix and its test row)
// Exit: 0 = time used up and nothing found, 3 = a reader crashed (input kept as crash-*.bin), 4 = a reader hung (hang-*.bin), 2 = usage.
#include "inifile.h"
#include "packet.h"
#include "file.h"
#include "../GuiRuntime/ModsModel.h"
#include <windows.h>
#include "abl.h"
#include "ablmc2_internal.h"
#include "gosfx/gosfxheaders.hpp"
#include "Gates/gate_cold.h"
#include "mlr/mlr.hpp"
#include "mlr/gosimagepool.hpp"
#include "mlr/mlrtexturepool.hpp"
#include "save_archive.h"
#include "csvfile.h"
#include "pak_zip.h"
#include "utils/Image.h"
#include "Gates/preferences_cfg.h"
#include "Gates/render_options_cfg.h"
#include "game_rules.h"
#include "early_cfg.h"
#include <cstdint>
#include <span>
#include <algorithm>
#include <atomic>
#include <iterator>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {
using Bytes = std::vector<char>;
using Clock = std::chrono::steady_clock;

// What the crash and hang handlers write out: the input in hand, the reader's name and where findings go.
Bytes g_case;
std::string g_reader, g_out;
std::atomic<unsigned long long> g_caseNo{0};
unsigned long long g_seed = 1;
// Inputs a reader accepted past its first check: a count of zero means the reader only ever saw refusals.
std::atomic<unsigned long long> g_accepted{0};

// The tool stops when it cannot get an input to a reader: a missing file is never reported as a reader that came back.
[[noreturn]] void fail(const char* what, const std::string& path)
{
	std::fprintf(stderr, "[FEED] ERROR: %s: %s\n", what, path.c_str());
	std::_Exit(2);
}

void keep(const char* kind)
{
	// A kept input is never overwritten: exclusive creation ("x"), the next free number when the name is taken (another run, another replay).
	const auto stem = g_out + "/" + kind + "-" + g_reader + "-s" + std::to_string(g_seed) + "-" + std::to_string(g_caseNo.load());
	std::string path;
	FILE* f = nullptr;
	for (int n = 0; n < 10000 && !f; ++n) {
		path = stem + (n ? "-" + std::to_string(n) : std::string()) + ".bin";
		f = std::fopen(path.c_str(), "wbx");
	}
	if (f) {
		std::fwrite(g_case.data(), 1, g_case.size(), f);
		std::fclose(f);
	}
	std::fprintf(stderr, "[FEED] %s in reader %s, %s: %s (%zu bytes)\n", kind, g_reader.c_str(), f ? "input kept" : "INPUT NOT KEPT", path.c_str(), g_case.size());
}
// The stack at the fault as offsets into this exe (resolve with llvm-symbolizer and the build's .pdb): a finding names its place without a debugger.
void printStack()
{
	void* frames[32];
	const USHORT n = CaptureStackBackTrace(0, 32, frames, nullptr);
	const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleA(nullptr));
	for (USHORT i = 0; i < n; ++i) std::fprintf(stderr, "[FEED]   frame %u: exe+0x%llx\n", static_cast<unsigned>(i), static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(frames[i]) - base));
}
void onCrash(int) { keep("crash"); printStack(); std::_Exit(3); }

// ---- the readers: each takes one input and does what the game does with such a file ----
void readFit(const Bytes& in)
{
	FitIniFile file;
	if (file.open(in.data(), static_cast<int>(in.size())) != NO_ERR) return;
	// Ask for every block and key the text names, each with the reader its type letter calls for.
	const std::string text(in.begin(), in.end());
	std::string block;
	size_t pos = 0;
	while (pos < text.size()) {
		const size_t end = std::min(text.find('\n', pos), text.size());
		const std::string line = text.substr(pos, end - pos);
		pos = end + 1;
		const size_t open = line.find('['), close = line.find(']');
		const size_t eq = line.find('=');
		if (eq == std::string::npos && open != std::string::npos && close != std::string::npos && close > open) {
			block = line.substr(open + 1, close - open - 1);
			file.seekBlock(block.c_str());
			continue;
		}
		if (eq == std::string::npos || block.empty()) continue;
		// "l name = 5", "st name = \"x\"", "f name = 1.0", "b name = TRUE", "l[4] name = 1,2,3,4"
		const size_t typeEnd = line.find_first_of(" \t");
		if (typeEnd == std::string::npos || typeEnd >= eq) continue;
		const std::string type = line.substr(0, typeEnd);
		size_t nameBegin = line.find_first_not_of(" \t", typeEnd), nameEnd = line.find_last_not_of(" \t", eq - 1);
		if (nameBegin == std::string::npos || nameEnd == std::string::npos || nameEnd < nameBegin) continue;
		const std::string name = line.substr(nameBegin, nameEnd - nameBegin + 1);
		char textOut[64];   // deliberately small: a long value must be cut, never run over
		long longs[8];
		float floats[8];
		long l = 0; float f = 0; bool b = false; unsigned char uc = 0;
		if (type.find('[') != std::string::npos) {
			file.readIdLongArray(name, longs, 8);
			file.readIdFloatArray(name, floats, 8);
			unsigned char bytes[8];
			file.readIdUCharArray(name, bytes, 8);
		} else if (type == "st") file.readIdString(name, textOut, sizeof(textOut) - 1);
		else if (type == "f") file.readIdFloat(name, f);
		else if (type == "b") file.readIdBoolean(name, b);
		else if (type == "uc" || type == "c") file.readIdUChar(name, uc);
		else file.readIdLong(name, l);
	}
	file.close();
}

void readPak(const Bytes& in)
{
	File image;
	if (image.open(in.data(), static_cast<int>(in.size())) != NO_ERR) return;
	PacketFile pak;
	if (pak.open(&image, static_cast<unsigned long>(in.size())) == NO_ERR) {
		const int count = std::min(pak.getNumPackets(), 4096);
		std::vector<unsigned char> dest;
		for (int i = 0; i < count; ++i) {
			if (pak.seekPacket(i) != NO_ERR) continue;
			const int size = pak.getPacketSize();
			if (size <= 0 || size > (64 << 20)) continue;   // the game's own callers refuse sizes like these; a reader that does not is a finding of its own row
			dest.resize(static_cast<size_t>(size));
			pak.readPacket(i, dest.data());
		}
		pak.close();
	}
	image.close();
}

void readJson(const Bytes& in)
{
	// The Mods window reads a mod.json through PlayerFrontEnd::modsmodel::listPacks(<mods folder>, deps): one folder "x" with a data/ folder
	// and the input as its mod.json.
	namespace fs = std::filesystem;
	const fs::path root = fs::path(g_out) / "_json_case";
	std::error_code ec;
	fs::create_directories(root / "x" / "data", ec);
	if (ec) fail("cannot stage the mod.json folder", root.string());
	{
		std::ofstream f(root / "x" / "mod.json", std::ios::binary | std::ios::trunc);
		f.write(in.data(), static_cast<std::streamsize>(in.size()));
		f.close();
		if (!f) fail("cannot write the staged mod.json", (root / "x" / "mod.json").string());
	}
	(void)PlayerFrontEnd::modsmodel::listPacks(root, "x");
}

// mc2.fx: the stream gosFX::EffectLibrary::Load reads at start-up and on every effects reload (mclib/effect_resources.cpp).
void readFx(const Bytes& in)
{
	static bool classes = false;
	if (!classes) {
		mc2::gate::markMainEntered();
		Stuff::InitializeClasses();
		MidLevelRenderer::InitializeClasses(64 * 1024, 16 * 1024, 1024, 4096, true);
		gosFX::InitializeClasses();
		// A texture-bearing effect state asks the pool, which the game has before it reads mc2.fx (mechcmd2.cpp, InitializeGameEngine).
		MidLevelRenderer::MLRTexturePool::Instance = new MidLevelRenderer::MLRTexturePool(new MidLevelRenderer::TGAFilePool("data" PATH_SEPARATOR "tgl" PATH_SEPARATOR "128" PATH_SEPARATOR));
		classes = true;
	}
	Bytes data = in;   // the library reads in place; a copy keeps g_case whole for the crash handler
	gosFX::EffectLibrary::Instance = new gosFX::EffectLibrary();
	Stuff::MemoryStream stream(data.data(), static_cast<DWORD>(data.size()));
	gosFX::EffectLibrary::Instance->Load(&stream);
	delete gosFX::EffectLibrary::Instance;   // its destructor shuts the spec library down, as a reload does
	gosFX::EffectLibrary::Instance = nullptr;
}

// A script source through the compile entry a mission load calls (ABLi_preProcess), over the game's own native registration.
struct AblSource { const Bytes* text; size_t offset; };
const Bytes* g_ablText = nullptr;
long ablOpen(void** file, const char* name)
{
	if (!g_ablText || std::strcmp(name, "case.abl") != 0) return -1;
	*file = new AblSource{g_ablText, 0};
	return 0;
}
long ablClose(void** file) { delete static_cast<AblSource*>(*file); *file = nullptr; return 0; }
bool ablEof(void* file) { const auto* s = static_cast<AblSource*>(file); return s->offset == s->text->size(); }
long ablRead(void* file, unsigned char* buffer, long length)
{
	auto* s = static_cast<AblSource*>(file);
	const size_t n = std::min<size_t>(static_cast<size_t>(std::max(length, 0L)), s->text->size() - s->offset);
	if (n) std::memcpy(buffer, s->text->data() + s->offset, n);
	s->offset += n;
	return static_cast<long>(n);
}
long ablRemaining(void* file) { const auto* s = static_cast<AblSource*>(file); return static_cast<long>(s->text->size() - s->offset); }
void ablFatal(long, mc2::czstring) {}   // a refused source is the answer, not a stop

void readAbl(const Bytes& in)
{
	g_ablText = &in;
	initABL();
	ABLFile::openCB = ablOpen; ABLFile::closeCB = ablClose; ABLFile::eofCB = ablEof;
	ABLFile::readCB = ablRead; ABLFile::remainingCB = ablRemaining; ABLFatalCallback = ablFatal;
	ABLi_setDebugPrintCallback(nullptr);
	long errors = 0;
	(void)ABLi_preProcess("case.abl", &errors);
	ABLi_close();
	g_ablText = nullptr;
}

// A save: the header and section-table checks of mc2::save::decode, with the header's own release line and fingerprints as the expected
// ones, so a damaged body is judged by the checks behind the header. Nothing is loaded into a mission.
void readSave(const Bytes& in)
{
	const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(in.data()), in.size());
	mc2::save::Archive head(bytes);
	mc2::save::Header header;
	head(header);
	mc2::save::Compatibility compat;
	if (head.good()) {
		compat.releaseLine = header.releaseLine.bytes;
		compat.dataFingerprint = header.dataFingerprint;
		compat.simRulesFingerprint = header.simRulesFingerprint;
	}
	mc2::save::Document document;
	(void)mc2::save::decode(bytes, compat, document);
}

// A CSV table as a pack entry is opened: a parent File over the bytes, then the child open the game uses, then every cell of a bounded grid.
void readCsv(const Bytes& in)
{
	struct Parent : File { void makeRoomForChild() { m_children.assign(1, nullptr); } };   // a pack's File has the slot; open(buffer) leaves none
	Parent parent;
	if (parent.open(in.data(), static_cast<int>(in.size())) != NO_ERR) return;
	parent.makeRoomForChild();
	CSVFile csv;
	if (csv.open(&parent, static_cast<unsigned long>(in.size())) == NO_ERR) {
		++g_accepted;
		for (DWORD row = 0; row < 64; ++row)
			for (DWORD col = 0; col < 32; ++col) {
				char text[64]; long l = 0; float f = 0; bool b = false; unsigned char uc = 0; short s = 0;
				csv.readString(row, col, text, sizeof(text));
				csv.readLong(row, col, l);
				csv.readFloat(row, col, f);
				csv.readBoolean(row, col, b);
				csv.readUChar(row, col, uc);
				csv.readShort(row, col, s);
			}
		csv.close();
	}
	parent.close();
}

// A zip pack: the reader maps a file, so the input is staged as one; every entry is read as the VFS reads it.
void readZip(const Bytes& in)
{
	namespace fs = std::filesystem;
	const fs::path root = fs::path(g_out) / "_zip_case";
	std::error_code ec;
	fs::create_directories(root, ec);
	if (ec) fail("cannot stage the pack folder", root.string());
	const fs::path file = root / "case.mc2pak";
	{
		std::ofstream f(file, std::ios::binary | std::ios::trunc);
		f.write(in.data(), static_cast<std::streamsize>(in.size()));
		f.close();
		if (!f) fail("cannot write the staged pack", file.string());
	}
	mc2::vfs::PakZip zip(file.string());
	if (!zip.valid()) return;
	++g_accepted;
	for (const auto& [key, entry] : zip.entries()) (void)zip.read(entry);
}

// A picture: the memory decoder the pack and loose-file loads call.
void readTga(const Bytes& in)
{
	Image image;
	if (image.loadTGA(reinterpret_cast<const unsigned char*>(in.data()), in.size())) ++g_accepted;
}

// An options file: the text readers of CPrefs::load (preferences, rules, render options) and of the early start (parseStartup).
void readCfg(const Bytes& in)
{
	const std::string text(in.begin(), in.end());
	FitIniFile file;
	mc2::options::Preferences prefs;
	if (!text.empty() && file.open(in.data(), static_cast<int>(in.size())) == NO_ERR) {
		++g_accepted;
		mc2::options::loadPreferences(file, prefs);
		if (const auto raw = mc2::options::cfg::get(text, "AudioDevice"); raw && raw->starts_with('"') && raw->ends_with('"'))
			(void)mc2::earlycfg::stringValue(*raw);
		mc2::options::forEachPreference(prefs, [&](const auto& key, auto& value, char) {
			using T = std::remove_cvref_t<decltype(value)>;
			if constexpr (std::is_array_v<T> && std::rank_v<T> == 1 && std::is_same_v<std::remove_extent_t<T>, char>) {
				const auto raw = mc2::options::cfg::get(text, key);
				std::string unquoted;
				if (raw) (void)mc2::options::unquotedText(*raw, unquoted);
			}
		});
		file.close();
	}
	mc2::rules::GameRules rules;
	mc2::rules::loadCfgText(rules, text);
	mc2::options::RenderOptions render;
	std::vector<mc2::options::Reject> rejects;
	mc2::options::cfg::loadFromText(render, text, &rejects);
	(void)mc2::earlycfg::parseStartup(text);
}

struct Reader { const char* name; const char* ext; void (*run)(const Bytes&); };
const Reader kReaders[] = {{"fit", ".fit", readFit}, {"pak", ".pak", readPak}, {"json", ".json", readJson},
                        {"fx", ".fx", readFx}, {"abl", ".abl", readAbl}, {"save", ".ims", readSave},
                        {"csv", ".csv", readCsv}, {"zip", ".mc2pak", readZip}, {"tga", ".tga", readTga}, {"cfg", ".cfg", readCfg}};

// ---- the damage: small, seeded, the kinds the 75 fix commits since 11-25 name (cut short, wrong count, number out of range) ----
Bytes damage(const Bytes& good, std::mt19937_64& rng)
{
	Bytes out = good;
	auto pick = [&](size_t n) { return n ? static_cast<size_t>(rng() % n) : 0; };
	static const unsigned int edge[] = {0u, 1u, 0x7fu, 0x80u, 0xffu, 0x7fffu, 0xffffu, 0x7fffffffu, 0x80000000u, 0xffffffffu};
	for (int step = 1 + static_cast<int>(pick(4)); step > 0 && !out.empty(); --step) {
		switch (pick(7)) {
		case 0: out.resize(pick(out.size() + 1)); break;                                            // cut short
		case 1: out[pick(out.size())] ^= static_cast<char>(1u << pick(8)); break;                    // one bit
		case 2: {                                                                                    // a 4-byte number at an edge value
			if (out.size() < 4) break;
			const size_t at = pick(out.size() / 4) * 4;
			const unsigned int v = edge[pick(std::size(edge))];
			std::memcpy(&out[at], &v, 4);
			break; }
		case 3: {                                                                                    // a piece twice
			const size_t from = pick(out.size()), len = std::min<size_t>(pick(256) + 1, out.size() - from);
			const Bytes piece(out.begin() + from, out.begin() + from + len);
			out.insert(out.begin() + pick(out.size()), piece.begin(), piece.end());
			break; }
		case 4: {                                                                                    // a piece gone
			const size_t from = pick(out.size()), len = std::min<size_t>(pick(256) + 1, out.size() - from);
			out.erase(out.begin() + from, out.begin() + from + len);
			break; }
		case 5: out.insert(out.begin() + pick(out.size()), 5000, 'A'); break;                        // one very long line or name
		default: {                                                                                   // a digit run turned huge or negative
			const size_t at = pick(out.size());
			for (size_t i = at; i < out.size(); ++i)
				if (out[i] >= '0' && out[i] <= '9') { const char* big = (rng() & 1) ? "-2147483649" : "99999999999"; out.insert(out.begin() + i, big, big + 11); break; }
			break; }
		}
	}
	if (out.size() > (8u << 20)) out.resize(8u << 20);
	return out;
}

// The whole file or the end of the tool: an empty file is a legitimate input, a file that cannot be opened or read to its end is not.
Bytes slurp(const std::filesystem::path& p)
{
	std::error_code ec;
	const auto size = std::filesystem::file_size(p, ec);
	std::ifstream f(p, std::ios::binary);
	if (ec || !f) fail("cannot open input", p.string());
	Bytes out(static_cast<size_t>(size));
	f.read(out.data(), static_cast<std::streamsize>(out.size()));
	if (static_cast<size_t>(f.gcount()) != out.size()) fail("partial read of input", p.string());
	return out;
}
} // namespace

int main(int argc, char** argv)
{
	std::string seedDir, replay, want = "all";
	unsigned long long seed = 1;
	int seconds = 110;
	for (int i = 1; i < argc; ++i) {
		const std::string a = argv[i];
		auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
		if (a == "--seconds") seconds = std::min(std::atoi(next().c_str()), 120);   // never more than two minutes in one run
		else if (a == "--seed") seed = std::strtoull(next().c_str(), nullptr, 10);
		else if (a == "--reader") want = next();
		else if (a == "--replay") replay = next();
		else if (seedDir.empty()) seedDir = a;
		else g_out = a;
	}
	g_seed = seed;
	for (int sig : {SIGSEGV, SIGABRT, SIGFPE, SIGILL}) std::signal(sig, onCrash);
	if (!replay.empty()) {
		for (const Reader& r : kReaders)
			if (want == r.name) { g_reader = r.name; g_out = "."; g_case = slurp(replay); r.run(g_case); std::puts("[FEED] replay: the reader came back"); return 0; }
		return 2;
	}
	if (seedDir.empty() || g_out.empty()) { std::puts("usage: mc2_feed_broken <good files> <findings> [--seconds N] [--seed N] [--reader fit|pak|json|fx|abl|save|csv|zip|tga|cfg|all]"); return 2; }
	std::filesystem::create_directories(g_out);

	// A reader that does not come back within 10 s has hung: keep the input and end the run.
	std::atomic<bool> done{false};
	std::thread watch([&] {
		unsigned long long last = 0; auto since = Clock::now();
		while (!done) {
			std::this_thread::sleep_for(std::chrono::milliseconds(500));
			const auto now = g_caseNo.load();
			// Only a reader with an input in hand can hang: while the corpus loads (no case yet) the clock stays at zero.
			if (now != last || now == 0) { last = now; since = Clock::now(); }
			else if (Clock::now() - since > std::chrono::seconds(10)) { keep("hang"); std::_Exit(4); }
		}
	});

	std::mt19937_64 rng(seed);
	const auto stop = Clock::now() + std::chrono::seconds(seconds);
	unsigned long long cases = 0;
	std::vector<std::pair<const Reader*, Bytes>> good;
	for (const auto& entry : std::filesystem::recursive_directory_iterator(seedDir))
		for (const Reader& r : kReaders)
			if (entry.is_regular_file() && entry.path().extension() == r.ext && (want == "all" || want == r.name) && entry.file_size() < (4u << 20))
				good.emplace_back(&r, slurp(entry.path()));
	if (good.empty()) { done = true; watch.join(); std::puts("[FEED] no good files of a known kind in the folder"); return 2; }
	while (Clock::now() < stop) {
		const auto& [reader, bytes] = good[static_cast<size_t>(rng() % good.size())];
		g_reader = reader->name;
		g_case = damage(bytes, rng);
		++g_caseNo;
		reader->run(g_case);
		++cases;
	}
	done = true;
	watch.join();
	std::printf("[FEED] %llu inputs from %zu good files, seed %llu, %d s: nothing crashed, nothing hung (%llu accepted by the csv, zip, tga and cfg readers)\n", cases, good.size(), seed, seconds, g_accepted.load());
	return 0;
}
