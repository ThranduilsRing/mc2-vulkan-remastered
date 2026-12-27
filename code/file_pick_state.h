#pragma once
// The answer of the native "Load from file" open dialog. The dialog answers on its own thread and the
// process outlives the Load menu, so an answer must never survive the menu that asked for it: arm() at menu
// open drops any leftover answer, disarm() at close drops it and refuses late ones.
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace mc2::ui {
class FilePickState {
public:
    void arm() {
        std::scoped_lock guard( lock_ );
        chosen_.clear();
        armed_ = true;
        acceptReply_ = false;
    }
    void disarm() {
        std::scoped_lock guard( lock_ );
        chosen_.clear();
        armed_ = false;
        acceptReply_ = false;
    }
    bool start() {
        std::scoped_lock guard( lock_ );
        // The native dialog may outlive this menu. Only one callback can be outstanding.
        if ( !armed_ || open_ )
            return false;
        open_ = acceptReply_ = true;
        return true;
    }
    void finish( const char* path ) {
        std::scoped_lock guard( lock_ );
        if ( acceptReply_ && path )
            chosen_ = path;
        open_ = acceptReply_ = false;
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
    bool open_ = false;
    bool acceptReply_ = false;
};
}
