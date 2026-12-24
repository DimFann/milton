#pragma once

#include "canvas/viewport/viewport.h"
#include "brushes/brush.h"
#include <utility>
#include <vector>

namespace mlt {

struct Sample {
    Point point;
    float pressure = 1;
    float tilt = 0;
};

struct Stroke {
    Brush brush;
    std::vector<Sample> samples;
};

class Document {
    std::vector<Stroke> strokes_;
    std::size_t visible_ = 0;
    Stroke preview_{};
    std::uint64_t revision_ = 0;

public:
    bool painting() const { return !preview_.samples.empty(); }
    std::size_t size() const { return visible_; }
    std::uint64_t revision() const { return revision_; }
    const Stroke& stroke(std::size_t index) const { return strokes_.at(index); }

    bool begin(const Brush& brush, Sample first)
    {
        if (painting() || brush.radius <= 0) return false;
        preview_.brush = brush;
        if (!(first.pressure >= 0 && first.pressure <= 1) || !std::isfinite(first.tilt)) return false;
        preview_.samples.push_back(first);
        ++revision_;
        return true;
    }

    bool append(Sample sample)
    {
        if (!painting() || !(sample.pressure >= 0 && sample.pressure <= 1) || !std::isfinite(sample.tilt)) return false;
        preview_.samples.push_back(sample);
        ++revision_;
        return true;
    }

    bool preview_line(Sample sample)
    {
        if (!painting() || !(sample.pressure >= 0 && sample.pressure <= 1)
            || !std::isfinite(sample.tilt)) return false;
        preview_.samples.resize(1);
        return append(sample);
    }

    bool commit()
    {
        if (!painting()) return false;
        strokes_.resize(visible_);
        strokes_.push_back(std::move(preview_));
        preview_ = {};
        ++visible_;
        ++revision_;
        return true;
    }

    void cancel() { preview_ = {}; ++revision_; }
    bool undo()
    {
        if (painting() || !visible_) return false;
        --visible_;
        ++revision_;
        return true;
    }

    bool redo()
    {
        if (painting() || visible_ == strokes_.size()) return false;
        ++visible_;
        ++revision_;
        return true;
    }

    template<class Visitor> bool visit(Visitor&& visitor) const
    {
        for (std::size_t i = 0; i < visible_; ++i)
            if (!visitor(strokes_[i])) return false;
        return !painting() || visitor(preview_);
    }
};

} // namespace mlt
