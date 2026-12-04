// Startup preload worker (see startup_preload.h).  The path list is built on the main thread from
// the FastFile list and the mod VFS winners (main-thread-owned registries); the worker only owns
// its path vector and a private read buffer.
#include "startup_preload.h"

#include "diagnostic_trace.h"
#include "Gates/gate.h"

#include "../mclib/fastfile.h"
#include "../mclib/ffile.h"
#include "../mclib/file.h"
#include "../mclib/vfs.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include "Platform/NativeFile.hpp"
#include "Platform/Thread.hpp"

extern FastFile** fastFiles;
extern long numFastFiles;

namespace {

constexpr unsigned long long kModBudgetBytes = 1536ull * 1024 * 1024;
constexpr unsigned long long kModFileMaxBytes = 96ull * 1024 * 1024;

struct Entry {
	std::string path;
	bool fromMod = false;
};

std::thread g_worker;
std::atomic<bool> g_stop{false};

void addModFile(std::string_view key, std::vector<Entry>& out)
{
	if (key.starts_with("data/movies/") || key.starts_with("data/sound") || key.starts_with("data/music"))
		return;
	const std::string_view abs = LookupModAbsolutePath(key) ? std::string_view(LookupModAbsolutePath(key)) : std::string_view();
	if (!abs.empty())
		out.push_back({std::string(abs), true});
}

// ModFitCallback ABI is fixed (absPath is const char*); forward straight into the string_view helper.
template <class KeyPtr>
void collectModFile(KeyPtr key, void* user)
{
	addModFile(std::string_view(key), *static_cast<std::vector<Entry>*>(user));
}

void runPlan(std::vector<Entry> plan)
{
	if (!mc2::platform::SupportsStartupCacheWarm())
		return;
	mc2::platform::BackgroundThread();
	constexpr size_t kChunk = 1u << 20;
	std::vector<char> buf(kChunk);
	unsigned long long bytes = 0, modBytes = 0;
	size_t files = 0;
	const auto t0 = std::chrono::steady_clock::now();
	for (const Entry& e : plan) {
		if (g_stop.load(std::memory_order_relaxed))
			break;
		mc2::platform::CacheWarmFile file(e.path.c_str());
		if (!file)
			continue;
		const auto size = file.size();
		if (e.fromMod && (size > kModFileMaxBytes || modBytes + size > kModBudgetBytes))
			continue;
		while (!g_stop.load(std::memory_order_relaxed)) {
			const auto got = file.read(buf);
			if (!got)
				break;
			bytes += got;
			if (e.fromMod)
				modBytes += got;
		}
		++files;
	}
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	if (mc2_diag::tagRequested("STARTUP_PRELOAD"))
	std::printf("[STARTUP_PRELOAD] done files=%zu mb=%.1f mod_mb=%.1f ms=%.0f%s\n", files,
		static_cast<double>(bytes) / (1024.0 * 1024.0), static_cast<double>(modBytes) / (1024.0 * 1024.0), ms,
		g_stop.load() ? " (stopped)" : "");
	std::fflush(stdout);
}

} // namespace

void startStartupPreload()
{
	if (g_worker.joinable())
		return;
	std::vector<Entry> plan;
	// Base archives first: they back every mission.
	// Warm only the active source: the pak when it serves (MC2_PAK on and present), else the FSTs.
	std::error_code pakEc;
	const bool pakServes = mc2::gate::get<"MC2_PAK">() && std::filesystem::is_regular_file("paks/stock.mc2pak", pakEc) &&
		mc2::vfs::stats().pakEligible > 0; // mounted and serving, not merely present
	if (pakServes)
		plan.push_back({"paks/stock.mc2pak", false});
	else
		for (long i = 0; i < numFastFiles; ++i)
			if (fastFiles && fastFiles[i] && fastFiles[i]->getFileName())
				plan.push_back({fastFiles[i]->getFileName(), false});
	const size_t archives = plan.size();
	// Then every mod-winning data file (the worker applies the mod size budget).
	EnumerateModFiles("data/", &collectModFile<const char*>, &plan);
	if (mc2_diag::tagRequested("STARTUP_PRELOAD"))
	std::printf("[STARTUP_PRELOAD] start source=%s archives=%zu mod_files=%zu\n", pakServes ? "pak" : "fst", archives, plan.size() - archives);
	std::fflush(stdout);
	g_worker = std::thread(runPlan, std::move(plan));
}

void stopStartupPreload()
{
	g_stop.store(true);
	if (g_worker.joinable())
		g_worker.join();
}

namespace {
// Exit paths that skip TerminateGameEngine (STOP/fatal, exit()) would destroy a joinable g_worker and
// call std::terminate. Declared after g_worker, so this guard is destroyed first; the worker checks
// g_stop every 1 MiB chunk, so the join is short.
struct PreloadExitGuard {
	~PreloadExitGuard() { stopStartupPreload(); }
} g_preloadExitGuard;
} // namespace
