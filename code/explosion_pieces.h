#pragma once
#include <cmath>

namespace mc2::explosion {
inline bool validChunk(float chunk) {
    return std::isfinite(chunk) && chunk >= 0.01f;
}
// Retain repeated subtraction and full final pieces: both affect existing balance.
class Pieces {
    float left_;
    float chunk_;
    float amount_;
    unsigned count_ = 0;
public:
    Pieces(float damage, float chunk)
        : left_(std::isfinite(damage) ? damage : 0.0f),
          chunk_(validChunk(chunk) ? chunk : 5.0f),
          amount_(left_ > chunk_ ? chunk_ : left_) {}
    float amount() const { return amount_; }
    bool next() {
        if (!(left_ > 0.0f) || count_ == 30000) return false;
        ++count_;
        left_ -= chunk_;
        return true;
    }
};
}
