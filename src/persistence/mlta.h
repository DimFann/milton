#pragma once

#include "canvas/document.h"
#include <cstring>
#include <limits>

namespace mlt::mlta {

// Version 2 encodes committed framework strokes in little-endian order.
// Each chunk is a four-byte tag, a uint32 payload length and its payload.
using Bytes = std::vector<std::uint8_t>;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
constexpr std::size_t max_samples = 8 * 1024 * 1024;
constexpr std::size_t max_strokes = 1024 * 1024;

namespace detail {
inline void write(Bytes& bytes, std::uint64_t value, unsigned width = 4)
{
    for (unsigned i = 0; i < width; ++i)
        bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

inline void scalar(Bytes& bytes, float value)
{
    std::uint32_t bits;
    std::memcpy(&bits, &value, 4);
    write(bytes, bits);
}

struct Reader {
    const Bytes& data;
    std::size_t cursor = 0;

    // Caller validates the complete fixed-size record before reading fields.
    std::uint64_t read(unsigned width = 4)
    {
        std::uint64_t value = 0;
        for (unsigned i = 0; i < width; ++i)
            value |= std::uint64_t(data[cursor++]) << (8 * i);
        return value;
    }

    std::int64_t coordinate()
    {
        auto bits = read(8);
        if (bits <= INT64_MAX) return static_cast<std::int64_t>(bits);
        return -1 - static_cast<std::int64_t>(~bits);
    }

    float scalar()
    {
        auto bits = static_cast<std::uint32_t>(read());
        float value;
        std::memcpy(&value, &bits, 4);
        return value;
    }
};

} // namespace detail

struct Presentation {
    Viewport view{};
    std::uint32_t background = 0xffffffff;
};

inline bool encode(const Document& doc, Bytes& output, const Presentation* presentation = nullptr)
{
    if (doc.size() > max_strokes || doc.painting()) return false;
    Bytes data{'M','L','T','A',2,0,0,0};
    if (doc.layers().empty() || doc.layers().size() > 4096) return false;
    for (const auto& l : doc.layers()) {
        if (l.name.size() > 65535) return false;
        data.insert(data.end(), {'L','A','Y','R'});
        detail::write(data, 20 + l.name.size());
        detail::write(data, l.id);
        detail::write(data, unsigned(l.visible) | (l.id == doc.active_layer() ? 2 : 0));
        detail::scalar(data, l.opacity);
        detail::write(data, l.blur, 8);
        data.insert(data.end(), l.name.begin(), l.name.end());
    }
    if (presentation) {
        const auto& v = presentation->view;
        if (v.units_per_pixel <= 0 || v.units_per_pixel > INT32_MAX || !std::isfinite(float(v.rotation))) return false;
        data.insert(data.end(), {'V','I','E','W'});
        detail::write(data, 52);
        for (auto value : {v.center.x,v.center.y,v.anchor.x,v.anchor.y,v.units_per_pixel}) detail::write(data,value,8);
        detail::scalar(data,float(v.rotation));
        detail::write(data,v.mirrored);
        detail::write(data,presentation->background);
    }
    std::size_t budget = max_samples;
    for (std::size_t i = 0; i < doc.size(); ++i) {
        const auto& stroke = doc.stroke(i);
        const auto& b = stroke.brush;
        const auto n = stroke.samples.size();
        if (!b.valid() || b.mode > PaintMode::fill || !n || n > budget) return false;
        budget -= n;
        data.insert(data.end(), {'S','T','R','K'});
        std::size_t length = 60 + 24*n + (b.bristles ? b.bristles->count*20 : 0);
        for (const auto& mask : stroke.masks) {
            if (mask.points.size() > budget) return false;
            budget -= mask.points.size();
            length += 8 + 16*mask.points.size();
        }
        detail::write(data, length);
        detail::write(data, stroke.layer);
        detail::write(data, unsigned(b.mode));
        detail::scalar(data, b.hardness);
        detail::scalar(data, b.minimum_opacity);
        detail::scalar(data, b.corner);
        detail::write(data, b.bristles ? b.bristles->count : 0);
        if (b.bristles) for (int i=0; i<b.bristles->count; ++i) {
            const auto& t = b.bristles->tips[i];
            for (auto v : {t.x,t.y,t.radius,t.minor,t.angle}) detail::write(data, std::uint32_t(v));
        }
        detail::write(data, stroke.masks.size());
        for (const auto& mask : stroke.masks) {
            detail::write(data, mask.inverted);
            detail::write(data, mask.points.size());
            for (auto p : mask.points) {
                detail::write(data, p.x, 8);
                detail::write(data, p.y, 8);
            }
        }
        detail::write(data, static_cast<std::uint32_t>(b.tip));
        detail::write(data, b.radius, 8);
        detail::write(data, b.rgba);
        detail::scalar(data, b.minimum_size);
        detail::scalar(data, b.aspect);
        detail::write(data, unsigned(b.pressure_size) | (b.preserve_opacity ? 2 : 0));
        detail::write(data, n);
        for (auto& s : stroke.samples) {
            detail::write(data, s.point.x, 8);
            detail::write(data, s.point.y, 8);
            detail::scalar(data, s.pressure);
            detail::scalar(data, s.tilt);
        }
    }
    output.swap(data);
    return true;
}

inline bool decode(const Bytes& data, Document& output, Presentation* presentation = nullptr)
{
    if (data.size() < 8 || std::memcmp(data.data(), "MLTA", 4)
        || (data[4] != 1 && data[4] != 2) || data[5] || data[6] || data[7]) return false;
    const bool extended = data[4] == 2;
    std::uint32_t active = 0;
    Presentation meta;
    bool view_seen = false;
    bool selected = false;
    bool has_layers = false;
    Document doc;
    detail::Reader in{data, 8};
    std::size_t budget = max_samples;
    while (in.cursor < data.size()) {
        if (data.size() - in.cursor < 8) return false;
        const bool view = extended && !std::memcmp(data.data() + in.cursor, "VIEW", 4);
        const bool layer = extended && !std::memcmp(data.data() + in.cursor, "LAYR", 4);
        const bool stroke = std::memcmp(data.data() + in.cursor, "STRK", 4) == 0;
        in.cursor += 4;
        const auto length = in.read();
        if (length > data.size() - in.cursor) return false;
        const auto end = in.cursor + length;
        if (view) {
            if (view_seen || length != 52) return false;
            view_seen = true;
            auto& v = meta.view;
            v.center = {in.coordinate(),in.coordinate()};
            v.anchor = {in.coordinate(),in.coordinate()};
            v.units_per_pixel = in.coordinate();
            v.rotation = in.scalar();
            auto mirrored = in.read();
            if (mirrored > 1 || v.units_per_pixel <= 0 || v.units_per_pixel > INT32_MAX
                || !std::isfinite(float(v.rotation))) return false;
            v.mirrored = mirrored != 0;
            meta.background = std::uint32_t(in.read());
            continue;
        }
        if (layer) {
            if (doc.size() || length < 20 || length > 65555 || doc.layers().size() >= 4096) return false;
            Layer l;
            l.id = std::uint32_t(in.read());
            if (has_layers && doc.snapshot().scene->find(l.id)) return false;
            const auto flags = in.read();
            if (flags > 3 || ((flags & 2) && selected)) return false;
            if (flags & 2) { selected = true; active = l.id; }
            l.visible = (flags & 1) != 0;
            l.opacity = in.scalar();
            l.blur = in.coordinate();
            l.name.assign(reinterpret_cast<const char*>(data.data() + in.cursor), length - 20);
            if (!doc.set_layer(l)) return false;
            if (!has_layers && l.id != 0 && !doc.remove_layer(0)) return false;
            doc.clear_history();
            has_layers = true;
            in.cursor = end;
            continue;
        }
        if (!stroke) {
            in.cursor += length;
            continue;
        }
        if (length < 32 || doc.size() >= max_strokes) return false;
        Brush b;
        std::vector<Mask> masks;
        if (extended) {
            if (!has_layers || length < 60 || !doc.select_layer(std::uint32_t(in.read()))) return false;
            b.mode = PaintMode(in.read());
            b.hardness = in.scalar();
            b.minimum_opacity = in.scalar();
            b.corner = in.scalar();
            auto tips = in.read();
            if (tips > MAX_BRISTLES || length < 60 + tips*20) return false;
            if (tips) {
                auto map = std::make_shared<SpeckleMap>();
                map->count = int(tips);
                auto integer = [&]() {
                    auto v = in.read();
                    return v <= INT32_MAX ? int(v) : -1-int(UINT32_MAX-v);
                };
                for (int i=0; i<map->count; ++i)
                    map->tips[i] = {integer(),integer(),integer(),integer(),integer()};
                b.bristles = map;
            }
            auto count = in.read();
            if (count > (end - in.cursor)/56) return false;
            masks.resize(count);
            for (auto& mask : masks) {
                if (end - in.cursor < 8) return false;
                auto inverted = in.read(), points = in.read();
                if (inverted > 1 || points < 3 || points > budget || points > (end-in.cursor)/16) return false;
                budget -= points;
                mask.inverted = inverted != 0;
                for (std::size_t j = 0; j < points; ++j)
                    mask.points.push_back({in.coordinate(), in.coordinate()});
            }
            if (end - in.cursor < 32) return false;
        }
        b.tip = static_cast<Tip>(in.read());
        b.radius = in.coordinate();
        b.rgba = static_cast<std::uint32_t>(in.read());
        b.minimum_size = in.scalar();
        b.aspect = in.scalar();
        const auto flags = in.read();
        b.pressure_size = (flags & 1) != 0;
        b.preserve_opacity = (flags & 2) != 0;
        const auto n = in.read();
        if (flags > (extended ? 3u : 1u) || !b.valid() || b.mode > PaintMode::fill || !n || n > budget || end - in.cursor != 24*n) return false;
        budget -= n;
        for (std::size_t i = 0; i < n; ++i) {
            Sample s{{in.coordinate(), in.coordinate()}, in.scalar(), in.scalar()};
            if (!(i == 0 ? doc.begin(b, s, std::move(masks)) : doc.append(s))) return false;
        }
        if (!doc.commit()) return false;
    }
    if (extended && (!selected || !doc.select_layer(active))) return false;
    doc.clear_history();
    if (presentation) *presentation = meta;
    output = std::move(doc);
    return true;
}

} // namespace mlt::mlta
