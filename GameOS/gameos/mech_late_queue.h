// Types the simulation worker registers with the mech batcher while a frame may be drawn. The worker changes no batcher table:
// it queues the type here under a small lock, and the render thread stages the queue at the start of finalizePending().
// "Ready" is the set of (key, lod) whose geometry is finalized, readable by the worker under the same lock.
//
// Lifetime of a taken entry: take() keeps the entries in an in-flight set until markReady(), so a type freed between take()
// and being ready is always seen by drop(). The render thread brackets each type with beginStage()/endStage() and builds
// geometry with the lock released; drop() marks matching entries dead and waits for the one staging now in progress (the
// freer never frees while it is read), and endStage() tells the render thread to roll back a type dropped during staging.
#ifndef MECH_LATE_QUEUE_H
#define MECH_LATE_QUEUE_H

#include <algorithm>
#include <atomic>
#include <condition_variable>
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

    // False when the (key, lod) is already finalized, queued or in flight: registering twice is a no-op.
    bool push(const void* key, void* shape, int lod) {
        std::lock_guard<std::mutex> g(m_);
        if (ready_.count({key, lod})) return false;
        for (const Entry& e : q_) if (e.key == key && e.lod == lod) return false;
        for (const InFlight& f : inFlight_) if (f.entry.key == key && f.entry.lod == lod) return false;
        dropped_.erase({key, lod});
        q_.push_back({key, shape, lod});
        pending_.store(true, std::memory_order_release);
        return true;
    }
    // The queued types in arrival order; the queue is empty afterwards and each entry stays in flight until markReady().
    std::vector<Entry> take() {
        std::lock_guard<std::mutex> g(m_);
        std::vector<Entry> out;
        out.swap(q_);
        for (const Entry& e : out) inFlight_.push_back({e, false, false, false});
        pending_.store(false, std::memory_order_release);
        return out;
    }
    // Render thread, before building geometry for an entry from take(). False when the type was dropped meanwhile: skip it.
    bool beginStage(const Entry& e) {
        std::lock_guard<std::mutex> g(m_);
        for (InFlight& f : inFlight_) {
            if (!sameEntry(f.entry, e)) continue;
            if (f.dead || f.active) return false;
            f.active = true;
            return true;
        }
        return false;
    }
    // Render thread, after reading the type (geometry built or skipped): the entry stays in flight until markReady().
    // True when drop() came while it was staged: the caller rolls back its staged records and must not mark it ready.
    bool endStage(const Entry& e) {
        std::lock_guard<std::mutex> g(m_);
        bool dropped = false;
        for (auto it = inFlight_.begin(); it != inFlight_.end(); ++it) {
            if (!sameEntry(it->entry, e)) continue;
            dropped = it->dead;
            if (dropped) inFlight_.erase(it);
            else { it->active = false; it->staged = true; }
            break;
        }
        cv_.notify_all();
        return dropped;
    }
    // The type (or one of its shapes) is being freed: it must not be staged. Waits for the one staging in progress if it
    // holds this type (at most one staging), so the freer does not free it while the render thread reads it.
    void drop(const void* p) {
        if (!p) return;
        std::unique_lock<std::mutex> g(m_);
        q_.erase(std::remove_if(q_.begin(), q_.end(), [p](const Entry& e) { return matches(e, p); }), q_.end());
        for (auto it = inFlight_.begin(); it != inFlight_.end();) {
            if (matches(it->entry, p)) {
                it->dead = true;
                if (!it->active) {
                    if (it->staged) dropped_.insert({it->entry.key, it->entry.lod});
                    it = inFlight_.erase(it);
                } else {
                    ++it;
                }
            } else {
                ++it;
            }
        }
        for (auto it = ready_.begin(); it != ready_.end();) {
            if (it->first == p) it = ready_.erase(it);
            else ++it;
        }
        pending_.store(!q_.empty(), std::memory_order_release);
        cv_.wait(g, [this, p] {
            for (const InFlight& f : inFlight_)
                if (f.active && matches(f.entry, p)) return false;
            return true;
        });
    }
    void clear() {
        std::lock_guard<std::mutex> g(m_);
        q_.clear();
        ready_.clear();
        inFlight_.clear();
        dropped_.clear();
        pending_.store(false, std::memory_order_release);
        cv_.notify_all();
    }
    bool pending() const { return pending_.load(std::memory_order_acquire); }
    size_t size() const { std::lock_guard<std::mutex> g(m_); return q_.size(); }

    // Published by the render/load thread once the geometry holding the type is finalized. False when the type was dropped
    // after it was staged: it is not ready and the caller must forget its records.
    bool markReady(const void* key, int lod) {
        std::lock_guard<std::mutex> g(m_);
        for (auto it = inFlight_.begin(); it != inFlight_.end();) {
            if (it->entry.key == key && it->entry.lod == lod) it = inFlight_.erase(it);
            else ++it;
        }
        if (dropped_.erase({key, lod}) != 0) return false;
        ready_.insert({key, lod});
        return true;
    }
    bool isReady(const void* key, int lod) const { std::lock_guard<std::mutex> g(m_); return ready_.count({key, lod}) != 0; }

    // Render/load thread: close a staging pass of finalizeGeometry() on BOTH exits — uploaded, or early return with an
    // empty vertex buffer (a type staged with no vertices is still ready). Runs upload() only when staging was not
    // empty, then marks every pending (type, lod) ready. A type dropped after staging is refused and eraseIndex forgets
    // its table entry so the address can stage again. Empties pending. Returns true when the pass was empty.
    template <class UploadFn, class Key, class EraseFn>
    bool finishStagingPass(bool stagingEmpty, bool& geometryFinalized, std::vector<Key>& pending,
                           UploadFn upload, EraseFn eraseIndex) {
        if (!stagingEmpty) upload();
        geometryFinalized = true;
        for (const Key& k : pending) {
            if (!markReady(k.type, k.lod)) eraseIndex(k);
        }
        pending.clear();
        return stagingEmpty;
    }

private:
    struct InFlight {
        Entry entry;
        bool  dead;
        bool  active;
        bool  staged;
    };
    static bool matches(const Entry& e, const void* p) { return e.key == p || e.shape == p; }
    static bool sameEntry(const Entry& a, const Entry& b) {
        return a.key == b.key && a.shape == b.shape && a.lod == b.lod;
    }

    mutable std::mutex m_;
    std::condition_variable cv_;
    std::vector<Entry> q_;
    std::vector<InFlight> inFlight_;
    std::set<std::pair<const void*, int>> ready_;
    std::set<std::pair<const void*, int>> dropped_;
    std::atomic<bool> pending_{false};
};

#endif
