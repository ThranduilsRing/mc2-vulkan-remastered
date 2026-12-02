#pragma once
// The answer of the native "Load from file" open dialog. The dialog answers on its own thread and the
// process outlives the Load menu, so an answer must never survive the menu that asked for it: arm() at menu
// open drops any leftover answer, disarm() at close drops it and refuses late ones.
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace mc2::ui {
class FilePickState {
public:
    std::atomic<bool> open{ false };	// a native dialog is showing

    void arm() {
        std::scoped_lock guard( lock_ );
        chosen_.clear();
        armed_ = true;
    }
    void disarm() {
        std::scoped_lock guard( lock_ );
        chosen_.clear();
        armed_ = false;
    }
    void put( std::string path ) {
        std::scoped_lock guard( lock_ );
        if ( armed_ )
            chosen_ = std::move( path );
    }
    std::optional<std::string> take() {
        std::scoped_lock guard( lock_ );
        if ( !armed_ || chosen_.empty() )
            return std::nullopt;
        std::string out = std::move( chosen_ );
        chosen_.clear();
        return out;
    }

private:
    std::mutex lock_;
    std::string chosen_;
    bool armed_ = false;
};
}
