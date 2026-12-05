#pragma once
// A fixed list of build steps that may run one per frame behind something else (the opening movie) and must always be finished
// synchronously before anything that needs the result. The owner arms it, slices it with step(), and calls finishAll() at every
// entry point that reads the product; finishAll() is a no-op once nothing is pending, and never re-enters itself.
namespace mc2 {
class DeferredSteps {
public:
    enum class Result { Idle, Progress, Done, Failed };
    void arm(int count) { count_ = count; next_ = 0; armed_ = count > 0; }
    bool pending() const { return armed_; }
    int next() const { return next_; }
    void cancel() { armed_ = false; }
    // Runs the next step; run(index) returns false when the step failed (the rest is abandoned). Done = the last step just ran.
    template <class F> Result step(F&& run) {
        if (!armed_ || running_) return Result::Idle;
        running_ = true;
        const bool ok = run(next_);
        running_ = false;
        if (!ok) { armed_ = false; return Result::Failed; }
        if (++next_ >= count_) { armed_ = false; return Result::Done; }
        return Result::Progress;
    }
    // Runs everything left. Idle when nothing was pending (or a step is already running up the stack), else the final result.
    template <class F> Result finishAll(F&& run) {
        Result last = Result::Idle;
        for (Result r; (r = step(run)) != Result::Idle; last = r)
            if (r != Result::Progress) return r;
        return last;
    }
private:
    int count_ = 0, next_ = 0;
    bool armed_ = false, running_ = false;
};
}
