#include "../Clock.hpp"
#include "../Crash.hpp"
#include "../Thread.hpp"
#include "../Memory.hpp"
#include "../Process.hpp"
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <memory>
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
namespace mc2::platform {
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
void LowestThreadPriority() { BackgroundThread(); }
bool DebuggerAttached() { return false; }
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
void OpenFolder(const wchar_t*) {} // No native crash dialog on POSIX.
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
