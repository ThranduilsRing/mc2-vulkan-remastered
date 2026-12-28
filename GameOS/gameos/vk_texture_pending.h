#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>

namespace mc2vk {
// A pending upload whose resident left the table was dropped or retired; its owner has to release the ref and ask again.
template<class Ref, class Contains>
bool residentTextureLost(const Ref& ref, Contains contains) {
    return ref && !contains(ref.get());
}

// Only a texture over a policy or device limit is reduced (top mips dropped or resampled); a full memory budget must refuse and retry.
inline constexpr bool textureExceedsPolicy(uint32_t width, uint32_t height, uint64_t uploadBytes, uint32_t maxEdge, uint64_t uploadCap) {
    return width > maxEdge || height > maxEdge || uploadBytes > uploadCap;
}

// Keep the last published UI image while an update is in flight. A terminally
// dropped update must release its source identity too, so even identical pixels retry.
template<class Entry, class Live, class Contains, class Ready>
void settlePendingUiTexture(Entry& e, Live live, Contains contains, Ready ready) {
    if (e.pending && (!live(e.pending.get()) || residentTextureLost(e.pending, contains))) {
        e.pending={}; e.source.reset();
    }
    if (e.texture && !live(e.texture.get())) e.texture={};
    if (e.pending && ready(e.pending.get())) e.texture=std::move(e.pending);
}

// Start a UI image upload when none is in flight and these bytes are not already shown (where-20). The source identity is
// recorded only when an acquisition started: a refused one (descriptor table full, bad size) used to record it anyway, so a
// page that already showed an older image kept that image forever. A refused source retries only every
// kUiAcquireRetryCalls calls, because every attempt hashes the whole page; new bytes try at once.
inline constexpr int kUiAcquireRetryCalls = 30;
template<class Entry, class Bytes, class Acquire>
void requestUiTexture(Entry& e, const Bytes& bytes, Acquire acquire) {
    if (e.pending || (e.source.lock()==bytes && e.texture)) return;
    if (e.refusedWait > 0 && e.refused.lock()==bytes) { --e.refusedWait; return; }
    e.pending=acquire();
    if (e.pending) { e.source=bytes; e.refused.reset(); e.refusedWait=0; }
    else { e.refused=bytes; e.refusedWait=kUiAcquireRetryCalls; }
}

// A refused upload keeps its decoded pixels, but never monopolizes a pump or retries forever.
// A deferred upload (memory full this frame) keeps its queue place without using an attempt, so room that frees later publishes it.
template<class Pending, class Uploads, class Budget, class Live, class Full, class Upload, class Drop, class Deferred>
void pumpPendingTextureUploads(Pending& pending, Uploads& uploads, Pending& batch, Budget& budget,
                               Live live, Full full, Upload upload, Drop drop, Deferred deferred) {
    for (std::size_t remaining=pending.size(); remaining && !pending.empty(); --remaining) {
        auto& p=pending.front();
        if (!live(p)) { pending.pop_front(); continue; }
        const std::size_t bytes=p.image->pixels.size();
        if (full() || !budget.reserve(bytes)) break;
        typename Uploads::value_type next{};
        next.handle=p.handle; next.bytes=bytes; next.contentVersion=p.contentVersion;
        if (!upload(p,next)) {
            budget.complete(bytes);
            if (deferred(p)) { auto retry=std::move(p); pending.pop_front(); pending.push_back(std::move(retry)); continue; }
            if (++p.attempts >= 3) { drop(p); pending.pop_front(); }
            else { auto retry=std::move(p); pending.pop_front(); pending.push_back(std::move(retry)); }
            continue;
        }
        uploads.push_back(std::move(next));
        batch.push_back(std::move(p));
        pending.pop_front();
    }
}

template<class Pending, class Uploads, class Budget, class Live, class Full, class Upload, class Drop>
void pumpPendingTextureUploads(Pending& pending, Uploads& uploads, Pending& batch, Budget& budget,
                               Live live, Full full, Upload upload, Drop drop) {
    pumpPendingTextureUploads(pending, uploads, batch, budget, live, full, upload, drop, [](const Pending&) { return false; });
}
} // namespace mc2vk
