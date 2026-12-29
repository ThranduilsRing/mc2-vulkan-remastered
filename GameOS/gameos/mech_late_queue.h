// Types the simulation worker registers with the mech batcher while a frame may be drawn. The worker changes no batcher table:
// it queues the type here under a small lock, and the render thread stages the queue at the start of finalizePending().
// "Ready" is the set of (key, lod) whose geometry is finalized, readable by the worker under the same lock.
#ifndef MECH_LATE_QUEUE_H
#define MECH_LATE_QUEUE_H

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

class MechLateQueue {
public:
    struct Entry {
        const void* key;
        void*       shape;   // the TG_TypeMultiShape to stage
        int         lod;
    };

    // False when the (key, lod) is already finalized or already queued: registering twice is a no-op.
    bool push(const void* key, void* shape, int lod) {
        std::lock_guard<std::mutex> g(m_);
        if (ready_.count({key, lod})) return false;
        for (const Entry& e : q_) if (e.key == key && e.lod == lod) return false;
        q_.push_back({key, shape, lod});
        pending_.store(true, std::memory_order_release);
        return true;
    }
    // The queued types in arrival order; the queue is empty afterwards.
    std::vector<Entry> take() {
        std::lock_guard<std::mutex> g(m_);
        std::vector<Entry> out;
        out.swap(q_);
        pending_.store(false, std::memory_order_release);
        return out;
    }
    // The type (or one of its shapes) is being freed: it must not be staged.
    void drop(const void* p) {
        if (!p) return;
        std::lock_guard<std::mutex> g(m_);
        q_.erase(std::remove_if(q_.begin(), q_.end(), [p](const Entry& e) { return e.key == p || e.shape == p; }), q_.end());
        for (auto it = ready_.begin(); it != ready_.end();) {
            if (it->first == p) it = ready_.erase(it);
            else ++it;
        }
        pending_.store(!q_.empty(), std::memory_order_release);
    }
    void clear() {
        std::lock_guard<std::mutex> g(m_);
        q_.clear();
        ready_.clear();
        pending_.store(false, std::memory_order_release);
    }
    bool pending() const { return pending_.load(std::memory_order_acquire); }
    size_t size() const { std::lock_guard<std::mutex> g(m_); return q_.size(); }

    // Published by the render/load thread once the geometry holding the type is finalized.
    void markReady(const void* key, int lod) { std::lock_guard<std::mutex> g(m_); ready_.insert({key, lod}); }
    bool isReady(const void* key, int lod) const { std::lock_guard<std::mutex> g(m_); return ready_.count({key, lod}) != 0; }

private:
    mutable std::mutex m_;
    std::vector<Entry> q_;
    std::set<std::pair<const void*, int>> ready_;
    std::atomic<bool> pending_{false};
};

#endif
