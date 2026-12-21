#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace dockfocus {
struct Item { float resting, expanded, half; };
// All nearest icons are protected, including the exact transition between
// two neighbours. Distant icons receive continuous slack; the opposite end
// may still overflow. No magnification scaling or resting-size changes.
inline float Constrain(float start,float width,float pointer,const std::vector<Item>& items) {
    if (items.empty()) return start;
    float best = std::numeric_limits<float>::infinity();
    const Item* focus = nullptr;
    for (const auto& i : items) {
        float d = std::abs(pointer-i.resting);
        if (d < best) { best=d; focus=&i; }
    }
    constexpr float inset=4.f, slope=4.f;
    float low=-std::numeric_limits<float>::infinity(), high=-low;
    for (const auto& i : items) {
        const float slack=slope*std::max(0.f,std::abs(pointer-i.resting)-best);
        low=std::max(low,inset+i.half-i.expanded-slack);
        high=std::min(high,width-inset-i.half-i.expanded+slack);
    }
    if (low<=high) return std::clamp(start,low,high);
    low=inset+focus->half-focus->expanded;
    high=width-inset-focus->half-focus->expanded;
    return low<=high ? std::clamp(start,low,high) : width/2-focus->expanded;
}
}
