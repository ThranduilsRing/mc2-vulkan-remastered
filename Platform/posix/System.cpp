#include "../Clock.hpp"
#include "../Crash.hpp"
#include "../Thread.hpp"
#include "../Memory.hpp"
#include "../Process.hpp"
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <pthread.h>
#include <sys/resource.h>
#ifdef __APPLE__
#include <mach/mach.h>
#else
#include <sys/syscall.h>
#endif
#include <unistd.h>
#include <time.h>
#ifdef __APPLE__
#include <crt_externs.h>
#include <mach-o/dyld.h>
#include <mach/mach_vm.h>
#include <malloc/malloc.h>
#include <sys/sysctl.h>
#else
#include <link.h>
#include <malloc.h>
#endif

namespace mc2::platform {
bool SupportsShaderHotReload() { return true; }

void* AllocateAlignedCrt(std::size_t size, std::size_t alignment) {
    return std::aligned_alloc(alignment, (size + alignment - 1) / alignment * alignment);
}
void FreeAlignedCrt(void* ptr) { std::free(ptr); }
#ifdef __APPLE__
std::size_t CrtAllocationSize(void* ptr) { return malloc_size(ptr); }
#else
std::size_t CrtAllocationSize(void* ptr) { return malloc_usable_size(ptr); }
#endif

bool EmitNativeDebugText(const char*) noexcept { return false; }
bool EmitNativeDebugText(std::string_view) noexcept { return false; }

bool IsBogusCallbackAddress(std::uintptr_t address)
{
#ifdef __APPLE__
    // Mach-O code addresses are validated against the VM region that holds them.
    mach_vm_address_t start = address;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const auto status = mach_vm_region(mach_task_self(), &start, &size, VM_REGION_BASIC_INFO_64,
        reinterpret_cast<vm_region_info_t>(&info), &count, &object);
    if (object != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), object);
    return status != KERN_SUCCESS || start > address || address - start >= size || !(info.protection & VM_PROT_EXECUTE);
#else
    // ELF PIE can put executable segments below the Windows image address floor.
    struct Query { std::uintptr_t address; bool executable = false; } query{address};
    dl_iterate_phdr([](dl_phdr_info* image, std::size_t, void* context) {
        auto& query = *static_cast<Query*>(context);
        for (unsigned i = 0; i < image->dlpi_phnum; ++i) {
            const auto& segment = image->dlpi_phdr[i];
            if (segment.p_type != PT_LOAD || !(segment.p_flags & PF_X)) continue;
            const auto begin = image->dlpi_addr + segment.p_vaddr;
            if (query.address >= begin && query.address - begin < segment.p_memsz) {
                query.executable = true;
                return 1;
            }
        }
        return 0;
    }, &query);
    return !query.executable;
#endif
}
std::uint64_t Counter() { timespec t{}; clock_gettime(CLOCK_MONOTONIC_RAW, &t); return static_cast<std::uint64_t>(t.tv_sec) * 1000000000 + t.tv_nsec; }
std::uint64_t CounterFrequency() { return 1000000000; }
void SleepNanoseconds(unsigned int ns) {
    timespec t{static_cast<time_t>(ns / 1000000000), static_cast<long>(ns % 1000000000)};
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {}
}
void TimerResolution(bool) {}
void SleepUntilPrecise(std::chrono::steady_clock::time_point due) { std::this_thread::sleep_until(due); }
namespace {
struct Thread { pthread_t id; };
void* threadEntry(void* p) { auto entry = *static_cast<void (**)()>(p); delete static_cast<void (**)()>(p); entry(); return nullptr; }
}
void* StartThread(void (*entry)(), std::size_t bytes) {
    auto t = std::make_unique<Thread>();
    auto arg = std::make_unique<void (*)()>(entry);
    pthread_attr_t attr; pthread_attr_init(&attr);
    int error = bytes ? pthread_attr_setstacksize(&attr, bytes) : 0;
    if (!error) error = pthread_create(&t->id, &attr, threadEntry, arg.get());
    pthread_attr_destroy(&attr);
    if (error) std::abort();
    arg.release(); return t.release();
}
void JoinThread(void* p) { auto* t = static_cast<Thread*>(p); if (t) { pthread_join(t->id, nullptr); delete t; } }
void DetachThread(void* p) { auto* t = static_cast<Thread*>(p); if (t) { pthread_detach(t->id); delete t; } }
void GuardThreadStack() {} // crashpad's signal handler owns its alternate stack.
#ifdef __APPLE__
void BackgroundThread() { pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0); }
std::uint32_t CurrentThreadId() { return pthread_mach_thread_np(pthread_self()); }
#else
void BackgroundThread() { setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 19); }
std::uint32_t CurrentThreadId() { return static_cast<std::uint32_t>(syscall(SYS_gettid)); }
#endif
void BelowNormalThreadPriority() {} // This priority adjustment is Windows-only.
void LowestThreadPriority() { BackgroundThread(); }
bool DebuggerAttached() { return false; }   // developers only: a stopped debugger on Linux is not probed, the gap check still covers a long stop
ProcessMemory QueryProcessMemory() {
    ProcessMemory result;
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
        result.peakWorkingSet = static_cast<std::uint64_t>(usage.ru_maxrss);
        result.pageFaults = usage.ru_minflt + usage.ru_majflt;
    }
#ifdef __APPLE__
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        result.workingSet = info.resident_size;
#else
    result.peakWorkingSet *= 1024;
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        unsigned long pages = 0, resident = 0;
        if (std::fscanf(f, "%lu %lu", &pages, &resident) == 2) result.workingSet = static_cast<std::uint64_t>(resident) * sysconf(_SC_PAGESIZE);
        std::fclose(f);
    }
#endif
    return result;
}
CpuSample SampleCpu() { return {}; } // Host-load diagnostic remains unknown off Windows.
std::optional<int> OtherGameProcesses() { return std::nullopt; }
[[noreturn]] void ExitImmediately(std::uint32_t code) { std::_Exit(static_cast<int>(code)); }
// The folder opens through the desktop's file manager: a file:// address from the UTF-8 path, every byte outside the unreserved set escaped.
void OpenFolder(const wchar_t* path) {
    if (!path || !*path) return;
    std::string url = "file://";
    for (const wchar_t* p = path; *p; ++p) {
        unsigned long c = static_cast<unsigned long>(*p);
        unsigned char bytes[4];
        int n = 0;
        if (c < 0x80) bytes[n++] = static_cast<unsigned char>(c);
        else if (c < 0x800) { bytes[n++] = 0xC0 | (c >> 6); bytes[n++] = 0x80 | (c & 0x3F); }
        else if (c < 0x10000) { bytes[n++] = 0xE0 | (c >> 12); bytes[n++] = 0x80 | ((c >> 6) & 0x3F); bytes[n++] = 0x80 | (c & 0x3F); }
        else { bytes[n++] = 0xF0 | (c >> 18); bytes[n++] = 0x80 | ((c >> 12) & 0x3F); bytes[n++] = 0x80 | ((c >> 6) & 0x3F); bytes[n++] = 0x80 | (c & 0x3F); }
        for (int i = 0; i < n; ++i) {
            const unsigned char b = bytes[i];
            const bool plain = (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '/' || b == '-' || b == '_' || b == '.' || b == '~';
            if (plain) url += static_cast<char>(b);
            else { static const char hex[] = "0123456789ABCDEF"; url += '%'; url += hex[b >> 4]; url += hex[b & 15]; }
        }
    }
    OpenUrl(url.c_str());
}
}

namespace mc2::platform { [[noreturn]] void RaiseFatalVerification() { std::abort(); } }

#include <spawn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
extern char** environ;
namespace mc2::platform {
ChildProcess SpawnBackground(const std::vector<std::string>& args, const char* log, bool idle, bool managed) {
    (void)idle; (void)managed;
    if (args.empty()) return {nullptr, nullptr, EINVAL};
    std::vector<char*> argv;
    for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions; posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    pid_t pid = -1;
    const int error = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    return {error ? nullptr : reinterpret_cast<void*>(static_cast<intptr_t>(pid)), nullptr, error};
}
std::optional<int> PollProcess(ChildProcess& child, unsigned timeoutMs) {
    if (!child.process) return {};
    const auto due = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const auto pid = static_cast<pid_t>(reinterpret_cast<intptr_t>(child.process));
    do {
        int status = 0;
        const auto result = waitpid(pid, &status, WNOHANG);
        if (result == pid) { child = {}; return WIFEXITED(status) ? WEXITSTATUS(status) : 1; }
        if (result < 0 && errno != EINTR) { child = {}; return 1; }
        if (!timeoutMs) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < due);
    return {};
}
void CancelProcess(ChildProcess& child) {
    if (child.process) {
        const auto pid = static_cast<pid_t>(reinterpret_cast<intptr_t>(child.process));
        kill(pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    }
    child = {};
}
}

#include "../VulkanHost.hpp"

bool gos_NoUserPresentRequested();
// Offscreen is for test runs (Xvfb); a player whose card cannot show the window gets the error, not a black window.
bool mc2::platform::AllowOffscreenPresentFallback() { return gos_NoUserPresentRequested(); }
void mc2::platform::LogLoadedGraphicsModules() {}
#include "../NativeFile.hpp"
#include <chrono>
#include <SDL3/SDL_vulkan.h>

namespace mc2::platform {

bool AppendVulkanSurfaceExtensions(std::vector<const char*>& extensions)
{
    unsigned count = 0;
    const auto names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!names) return false;
    extensions.assign(names, names + count);
    return true;
}

bool RetainVulkanDriver() { return false; }

std::filesystem::path StreamPath(const std::filesystem::path& path) { return path; }

const char* WriteStagedFile(const std::filesystem::path& requested, std::span<const unsigned char> bytes)
{
    std::filesystem::path path;
    if (!ResolveStagedDestination(requested, path)) return "file_replace";
    std::filesystem::path temporary;
    int fd = -1;
    const auto process = getpid();
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    // A crash leaves only its own staging file; exclusive creation isolates concurrent saves.
    for (int attempt = 0; attempt < 64; ++attempt) {
        temporary = path;
        temporary += ".pending." + std::to_string(process) + "." + std::to_string(stamp) + "." + std::to_string(attempt);
        fd = open(temporary.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        if (fd >= 0 || errno != EEXIST) break;
    }
    if (fd < 0) return "file_create";
    const char* error = nullptr;
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto written = write(fd, bytes.data() + offset, bytes.size() - offset);
        if (written <= 0) { error = "file_write"; break; }
        offset += static_cast<std::size_t>(written);
    }
    const int flushed = fsync(fd);
    const int closed = close(fd);
    if (flushed != 0 || closed != 0) error = error ? error : "file_flush";
    if (!error) {
        std::error_code ec;
        std::filesystem::rename(temporary, path, ec);
        if (ec) error = "file_replace";
    }
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    }
    return error;
}
}

#include <algorithm>

void mc2::platform::QuerySystemRam(std::uint64_t& used, std::uint64_t& total)
{
	used = total = 0;
#ifdef __APPLE__
	std::uint64_t memory = 0;
	std::size_t bytes = sizeof( memory );
	if ( sysctlbyname( "hw.memsize", &memory, &bytes, nullptr, 0 ) != 0 )
		return;
	total = memory;
	vm_statistics64_data_t vm{};
	mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
	if ( host_statistics64( mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>( &vm ), &count ) == KERN_SUCCESS )
	{
		const std::uint64_t available = ( static_cast<std::uint64_t>( vm.free_count ) + vm.inactive_count + vm.purgeable_count ) * vm_page_size;
		used = total - std::min( total, available );
	}
#else
	if ( FILE* file = std::fopen( "/proc/meminfo", "r" ) )
	{
		char line[128];
		unsigned long totalKb = 0, availableKb = 0;
		while ( std::fgets( line, sizeof( line ), file ) )
			if ( std::sscanf( line, "MemTotal: %lu", &totalKb ) == 1 )
				continue;
			else if ( std::sscanf( line, "MemAvailable: %lu", &availableKb ) == 1 )
				break;
		std::fclose( file );
		total = static_cast<std::uint64_t>( totalKb ) * 1024;
		used = static_cast<std::uint64_t>( totalKb - std::min( totalKb, availableKb ) ) * 1024;
	}
#endif
}

unsigned mc2::platform::InvokeProtected(void (*action)(void*), void* context, void**)
{
    action(context);
    return 0;
}

#include <fstream>
#include <iterator>

namespace mc2::platform {
std::vector<std::string> PythonCommand() { return {"python3"}; }

void SetProcessEnvironment(const char* key, const char* value)
{
    if (*value) setenv(key, value, 1);
    else unsetenv(key);
}

std::string ReadReplaceableFile(const std::filesystem::path& path)
{
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool ReplaceConfigFile(const std::string& temporary, const std::string& path)
{
    std::error_code ec;
    std::filesystem::rename(temporary, path, ec);
    return !ec;
}
}

#include "../ContractProcess.hpp"
#include <chrono>

namespace mc2::platform {
std::filesystem::path CurrentExecutable()
{
#ifdef __APPLE__
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> module(size);
    if (_NSGetExecutablePath(module.data(), &size) != 0) return {};
    return std::filesystem::path(module.data());
#else
    char module[4096];
    const auto size = readlink("/proc/self/exe", module, sizeof(module) - 1);
    if (size < 0) return {};
    module[size] = 0;
    return std::filesystem::path(module);
#endif
}

std::filesystem::path contractExecutable(const char* name)
{
    const auto executable = CurrentExecutable();
    if (executable.empty()) return {};
    return executable.parent_path() / name;
}

// Every probe owns its child and waits for it, including the timeout path.
int runContractChild(const std::filesystem::path& executable,
                            std::initializer_list<const char*> args, unsigned timeoutMs)
{
    std::vector<const char*> argv{executable.c_str()};
    argv.insert(argv.end(), args.begin(), args.end());
    argv.push_back(nullptr);
    const auto child = fork();
    if (child < 0) return -1;
    if (child == 0) {
        execv(executable.c_str(), const_cast<char* const*>(argv.data()));
        _exit(127);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    int status = 0;
    for (;;) {
        const auto result = waitpid(child, &status, WNOHANG);
        if (result == child) return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        if (result < 0 && errno != EINTR) return -1;
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
            return -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
}

#include <sys/mman.h>
#include <sys/stat.h>

namespace mc2::platform {
ReadOnlyMapping::ReadOnlyMapping(std::string_view path) {
    const std::string owned(path);
    const auto fd = ::open(owned.c_str(), O_RDONLY);
    fd_ = fd;
    struct stat st{};
    if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 0) {
        size = static_cast<uint64_t>(st.st_size);
        void* p = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (p != MAP_FAILED) data = static_cast<const uint8_t*>(p);
    }
}
ReadOnlyMapping::~ReadOnlyMapping() { if (data) munmap(const_cast<uint8_t*>(data), size); if (fd_ >= 0) ::close(fd_); }
}

int mc2::platform::ProcessId() { return getpid(); }

bool mc2::platform::ProcessAlive(int pid)
{
    return pid > 0 && (kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH);
}

bool mc2::platform::ReplaceNativeFile(const std::filesystem::path& source, const std::filesystem::path& destination, bool overwrite)
{
    const int fd = open(source.c_str(), O_RDONLY);
    if (fd < 0) return false;
    const bool flushed = fsync(fd) == 0; // data reaches the disk before the old file is replaced
    close(fd);
    if (!flushed) return false;
    if (!overwrite) {
        if (link(source.c_str(), destination.c_str()) == 0) {
            unlink(source.c_str());
            return true;
        }
        if (errno == EEXIST) return false;
        // No hard links here (vfat, exFAT, CIFS): refuse an existing target, then rename.
        struct stat existing{};
        if (lstat(destination.c_str(), &existing) == 0 || errno != ENOENT) return false;
        std::error_code renameError;
        std::filesystem::rename(source, destination, renameError);
        return !renameError;
    }
    std::error_code ec;
    std::filesystem::rename(source, destination, ec);
    return !ec;
}

std::FILE* mc2::platform::OpenTraceFile(const std::filesystem::path&) { return nullptr; }

#ifdef __APPLE__
char* const* mc2::platform::ProcessEnvironment() { return *_NSGetEnviron(); }
#else
char* const* mc2::platform::ProcessEnvironment() { return environ; }
#endif

void mc2::platform::InstallInvalidParameterHandler(void (*)()) {}
void mc2::platform::InjectInvalidParameterFault() {}

#include <dlfcn.h>

mc2::platform::RenderDocModule mc2::platform::FindRenderDoc()
{
    auto module = dlopen("librenderdoc.so", RTLD_NOW | RTLD_NOLOAD);
    if (!module) module = dlopen("librenderdoc.so", RTLD_NOW);
    return {module, module ? dlsym(module, "RENDERDOC_GetAPI") : nullptr, "reason=librenderdoc_not_found"};
}

bool mc2::platform::ReadMappedFile(bool (*read)(void*), void* context)
{
    return read(context);
}

bool mc2::platform::SupportsStartupCacheWarm() { return false; }
mc2::platform::CacheWarmFile::CacheWarmFile(const char*) {}
mc2::platform::CacheWarmFile::~CacheWarmFile() = default;
std::uint64_t mc2::platform::CacheWarmFile::size() const { return 0; }
std::size_t mc2::platform::CacheWarmFile::read(std::span<char>) { return 0; }

bool mc2::platform::ContainedLogFile::open(const std::filesystem::path& directory, std::string_view name, void (*betweenOpens)(),
    void (*afterFileOpen)())
{
    close();
    const int folder = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (folder < 0)
        return false;
    if (betweenOpens) betweenOpens();
    // A file that exists under the name is never opened: one with one link may still be a save whose other link was removed
    // after the open. A new file is made exclusively in the held folder under a name no script may use ('~'), then renamed over
    // the name; that only drops what was there from script-logs (a link to a save elsewhere leaves the save as it is).
    static std::atomic<unsigned> serial{0};
    const std::string leaf(name);
    const std::string fresh = "~" + std::to_string(::getpid()) + "-" + std::to_string(serial++) + "~" + leaf;
    const int file = ::openat(folder, fresh.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC, 0644);
    if (file >= 0) {
        if (afterFileOpen) afterFileOpen();
        if (::renameat(folder, fresh.c_str(), folder, leaf.c_str()) == 0) {
            fd_ = file;
        } else {
            ::unlinkat(folder, fresh.c_str(), 0);
            ::close(file);
        }
    }
    ::close(folder);
    return isOpen();
}

void mc2::platform::ContainedLogFile::write(std::string_view text)
{
    while (fd_ >= 0 && !text.empty()) {
        const ssize_t written = ::write(fd_, text.data(), text.size());
        if (written <= 0)
            close();
        else
            text.remove_prefix(static_cast<std::size_t>(written));
    }
}

void mc2::platform::ContainedLogFile::close()
{
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}
