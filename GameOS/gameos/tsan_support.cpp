// MC2_TSAN builds only (CMakeLists.txt adds this file to mc2 when -DMC2_TSAN=ON; nothing else compiles it).
// getcwd(NULL, 0): libc++'s std::filesystem::current_path frees the buffer glibc allocated with an internal malloc the ThreadSanitizer
// runtime never saw, which aborts the process in the TSan allocator ("CHECK failed: sanitizer_allocator_secondary.h"). This definition
// takes the buffer from the intercepted malloc instead; for a caller-supplied buffer it behaves as POSIX getcwd.
#ifdef MC2_TSAN
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <sys/syscall.h>
#include <unistd.h>

extern "C" char* getcwd(char* buf, size_t size)
{
    char tmp[PATH_MAX];
    const long n = syscall(SYS_getcwd, tmp, sizeof tmp); // length including the NUL
    if (n < 0)
        return nullptr; // errno set by syscall()
    if (!buf) {
        buf = static_cast<char*>(std::malloc(size > static_cast<size_t>(n) ? size : static_cast<size_t>(n)));
        if (!buf) {
            errno = ENOMEM;
            return nullptr;
        }
    } else if (size < static_cast<size_t>(n)) {
        errno = ERANGE;
        return nullptr;
    }
    std::memcpy(buf, tmp, static_cast<size_t>(n));
    return buf;
}
#endif
