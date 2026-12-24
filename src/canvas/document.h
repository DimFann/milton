#pragma once

#include "scene.h"
#include <utility>

namespace mlt {

class Document {
    // Common append operations keep one stroke reference. Structural edits
    // swap scenes and share all unchanged strokes with the previous state.
    struct Edit {
        StrokeRef add;
        std::shared_ptr<Scene> other;
    };
    std::shared_ptr<Scene> scene_ = std::make_shared<Scene>();
    std::vector<Edit> undo_, redo_;
    Stroke preview_{};
    std::uint64_t revision_ = 0;

    void detach()
    {
        if (!scene_.unique()) scene_ = std::make_shared<Scene>(*scene_);
    }

    bool replace(std::shared_ptr<Scene> next)
    {
        if (painting()) return false;
        undo_.push_back({{}, scene_});
        scene_ = std::move(next);
        redo_.clear();
        ++revision_;
        return true;
    }

    bool replay(std::vector<Edit>& from, std::vector<Edit>& to, bool forward)
    {
        if (painting() || from.empty()) return false;
        Edit edit = from.back();
        if (edit.other) scene_.swap(edit.other);
        else {
            detach();
            if (forward) scene_->strokes.push_back(edit.add);
            else scene_->strokes.pop_back();
        }
        to.push_back(std::move(edit));
        from.pop_back();
        ++revision_;
        return true;
    }

public:
    bool painting() const { return !preview_.samples.empty(); }
    std::size_t size() const { return scene_->strokes.size(); }
    std::uint64_t revision() const { return revision_; }
    const Stroke& stroke(std::size_t index) const { return *scene_->strokes.at(index); }
    const std::vector<Layer>& layers() const { return scene_->layers; }
    std::uint32_t active_layer() const { return scene_->active; }
    bool current(const Snapshot& s) const { return revision_ == s.revision && scene_ == s.origin; }

    Snapshot snapshot() const
    {
        if (!painting()) return {scene_, revision_, scene_};
        auto next = std::make_shared<Scene>(*scene_);
        Stroke preview = preview_;
        if (preview.prepare()) next->strokes.push_back(std::make_shared<const Stroke>(std::move(preview)));
        return {next, revision_, scene_};
    }

    bool select_layer(std::uint32_t id)
    {
        if (painting() || !scene_->find(id)) return false;
        detach();
        scene_->active = id;
        return true;
    }

    bool set_layer(Layer layer)
    {
        if (painting() || !(layer.opacity >= 0 && layer.opacity <= 1) || layer.blur < 0) return false;
        auto next = std::make_shared<Scene>(*scene_);
        for (auto& l : next->layers) if (l.id == layer.id) {
            l = std::move(layer);
            return replace(next);
        }
        next->active = layer.id;
        next->layers.push_back(std::move(layer));
        return replace(next);
    }

    bool remove_layer(std::uint32_t id)
    {
        if (painting() || layers().size() < 2 || !scene_->find(id)) return false;
        auto next = std::make_shared<Scene>();
        next->layers.clear();
        for (const auto& l : layers()) if (l.id != id) next->layers.push_back(l);
        for (const auto& s : scene_->strokes) if (s->layer != id) next->strokes.push_back(s);
        next->active = active_layer() == id ? next->layers.back().id : active_layer();
        return replace(next);
    }

    // Apply an all-or-nothing change to intersecting strokes on the active layer.
    template<class Change> bool edit(const Bounds& region, Change&& change)
    {
        if (painting()) return false;
        auto next = std::make_shared<Scene>(*scene_);
        bool changed = false;
        for (auto& s : next->strokes) if (s->layer == active_layer() && s->bounds.overlaps(region)) {
            Stroke copy = *s;
            if (!change(copy) || !copy.prepare() || copy.layer != active_layer()) return false;
            s = std::make_shared<const Stroke>(std::move(copy));
            changed = true;
        }
        return changed && replace(next);
    }

    bool begin(const Brush& brush, Sample first, std::vector<Mask> masks = {})
    {
        if (painting() || !brush.valid() || !first.valid() || masks.size() > 8
            || (brush.mode == PaintMode::fill && masks.empty())) return false;
        for (const auto& mask : masks) if (mask.points.size() < 3) return false;
        preview_ = {brush, {first}, active_layer(), std::move(masks)};
        if (brush.bristles) preview_.brush.bristles = std::make_shared<const SpeckleMap>(*brush.bristles);
        ++revision_;
        return true;
    }

    bool append(Sample sample)
    {
        if (!painting() || !sample.valid()) return false;
        preview_.samples.push_back(sample);
        ++revision_;
        return true;
    }

    bool preview_line(Sample sample)
    {
        if (!painting() || !sample.valid()) return false;
        preview_.samples.resize(1);
        return append(sample);
    }

    bool commit()
    {
        if (!painting() || !preview_.prepare()) return false;
        detach();
        auto stroke = std::make_shared<const Stroke>(std::move(preview_));
        preview_ = {};
        scene_->strokes.push_back(stroke);
        undo_.push_back({stroke, {}});
        redo_.clear();
        ++revision_;
        return true;
    }

    void cancel() { preview_ = {}; ++revision_; }
    bool undo() { return replay(undo_, redo_, false); }
    bool redo() { return replay(redo_, undo_, true); }
    void clear_history() { undo_.clear(); redo_.clear(); }

    template<class Visitor> bool visit(Visitor&& visitor) const
    {
        return snapshot().visit(visitor);
    }
};

} // namespace mlt
