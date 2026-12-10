// tests/unit/tsan_barrier.h -- a std::barrier stand-in the sanitizers can see through.
// WHY: libc++ keeps the std::barrier phase algorithm in libc++.so (__arrive_barrier_algorithm_base), which is not TSan-instrumented, so
// ThreadSanitizer sees no happens-before edge across arrive_and_wait() and reports every handoff of plain data as a race (proved with a
// 15-line std::barrier-only repro, see docs/box-exit.md). A mutex + condition_variable barrier is modelled by TSan and has the same semantics
// for the fixed-party arrive_and_wait() these tests use.
#ifndef MC2_TESTS_TSAN_BARRIER_H
#define MC2_TESTS_TSAN_BARRIER_H

#include <condition_variable>
#include <cstddef>
#include <mutex>

namespace mc2test {

class Barrier {
public:
    explicit Barrier(std::ptrdiff_t parties) : parties_(parties) {}
    void arrive_and_wait() {
        std::unique_lock<std::mutex> lk(m_);
        const unsigned long long gen = generation_;
        if (++arrived_ == parties_) { arrived_ = 0; ++generation_; cv_.notify_all(); }
        else cv_.wait(lk, [&] { return gen != generation_; });
    }
private:
    std::mutex m_;
    std::condition_variable cv_;
    std::ptrdiff_t parties_;
    std::ptrdiff_t arrived_ = 0;
    unsigned long long generation_ = 0;
};

}  // namespace mc2test

#endif  // MC2_TESTS_TSAN_BARRIER_H
