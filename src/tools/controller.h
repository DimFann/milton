#pragma once

#include "canvas/document.h"

namespace mlt {

// Tools receive canvas coordinates. The controller owns capture and edit lifetime.
struct Tool {
    virtual ~Tool() = default;
    virtual bool begin(Document& doc, const Brush& brush, Sample first) = 0;
    virtual bool move(Document& doc, Sample sample) = 0;
    virtual bool finish(Document& doc) { return doc.commit(); }
    virtual void cancel(Document& doc) { doc.cancel(); }
};

struct Freehand : Tool {
    bool begin(Document& doc, const Brush& brush, Sample first) override
    {
        return doc.begin(brush, first);
    }
    bool move(Document& doc, Sample sample) override { return doc.append(sample); }
};

struct Line : Freehand {
    bool move(Document& doc, Sample sample) override { return doc.preview_line(sample); }
};

class ToolController {
    Document& document;
    Viewport& view;
    Tool* selected = nullptr;
    std::uint64_t pointer = 0;

public:
    Brush brush;
    ToolController(Document& doc, Viewport& viewport) : document(doc), view(viewport) {}
    ToolController(const ToolController&) = delete;
    ToolController& operator=(const ToolController&) = delete;

    // The caller owns the tool and must keep it alive while selected.
    void select(Tool& tool)
    {
        cancel();
        selected = &tool;
    }

    bool active() const { return pointer != 0; }

    bool press(std::uint64_t id, Point pixel, float pressure = 1, float tilt = 0)
    {
        Point p;
        if (!selected || active() || !id || !view.to_canvas(pixel, p)) return false;
        if (!selected->begin(document, brush, {p, pressure, tilt})) return false;
        pointer = id;
        return true;
    }

    bool motion(std::uint64_t id, Point pixel, float pressure = 1, float tilt = 0)
    {
        Point p;
        return active() && id == pointer && view.to_canvas(pixel, p)
            && selected->move(document, {p, pressure, tilt});
    }

    bool release(std::uint64_t id)
    {
        if (!active() || id != pointer) return false;
        if (!selected->finish(document)) {
            cancel();
            return false;
        }
        pointer = 0;
        return true;
    }

    void cancel()
    {
        if (active()) selected->cancel(document);
        pointer = 0;
    }
};

} // namespace mlt
