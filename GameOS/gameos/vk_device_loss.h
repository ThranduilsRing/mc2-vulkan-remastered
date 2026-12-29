#pragma once
#include <atomic>

namespace mc2vk::infra {

// The WSI thread may hold the queue lock while the renderer waits for it. Publish
// the first failing operation there, but leave fault queries to the render owner.
class DeviceLoss {
public:
    static constexpr int lost = -4;   // VK_ERROR_DEVICE_LOST
    bool observe(int result, const char* operation, bool renderOwner) {
        if (result != lost) return false;
        const char* expected = nullptr;
        first_.compare_exchange_strong(expected, operation);
        return renderOwner;
    }
    const char* first() const { return first_.load(); }

private:
    std::atomic<const char*> first_{};   // operation names are string literals
};

} // namespace mc2vk::infra
