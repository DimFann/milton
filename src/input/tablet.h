#pragma once

#include <cstdint>

namespace mlt {

struct TabletPoint {
    int x, y;
    float pressure, tilt_degrees;
    bool has_tilt;
};

// A release may carry historical samples that were collected before lift-off.
struct TabletFrame {
    static constexpr int capacity = 128;
    TabletPoint points[capacity];
    int count;
    int orientation;
    bool proximity, down, lower, upper;
    float tilt_degrees;
    bool has_tilt;
    std::uint64_t timestamp_ns;
};

} // namespace mlt
