#pragma once

#include "canvas/document.h"
#include <cstring>
#include <limits>

namespace mlt::mlta {

// Version 1 encodes committed framework strokes in little-endian order.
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

inline bool valid(const Brush& b)
{
    return b.radius > 0 && b.tip <= Tip::bristle && b.minimum_size >= 0 && b.minimum_size <= 1
        && b.aspect > 0 && b.aspect <= 1;
}
} // namespace detail

inline bool encode(const Document& doc, Bytes& output)
{
    if (doc.size() > max_strokes || doc.painting()) return false;
    Bytes data{'M','L','T','A',1,0,0,0};
    std::size_t budget = max_samples;
    for (std::size_t i = 0; i < doc.size(); ++i) {
        const auto& stroke = doc.stroke(i);
        const auto& b = stroke.brush;
        const auto n = stroke.samples.size();
        if (!detail::valid(b) || !n || n > budget) return false;
        budget -= n;
        data.insert(data.end(), {'S','T','R','K'});
        detail::write(data, 32 + 24*n);
        detail::write(data, static_cast<std::uint32_t>(b.tip));
        detail::write(data, b.radius, 8);
        detail::write(data, b.rgba);
        detail::scalar(data, b.minimum_size);
        detail::scalar(data, b.aspect);
        detail::write(data, b.pressure_size);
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

inline bool decode(const Bytes& data, Document& output)
{
    if (data.size() < 8 || std::memcmp(data.data(), "MLTA\1\0\0\0", 8)) return false;
    Document doc;
    detail::Reader in{data, 8};
    std::size_t budget = max_samples;
    while (in.cursor < data.size()) {
        if (data.size() - in.cursor < 8) return false;
        const bool stroke = std::memcmp(data.data() + in.cursor, "STRK", 4) == 0;
        in.cursor += 4;
        const auto length = in.read();
        if (length > data.size() - in.cursor) return false;
        if (!stroke) {
            in.cursor += length;
            continue;
        }
        if (length < 32 || doc.size() >= max_strokes) return false;
        Brush b;
        b.tip = static_cast<Tip>(in.read());
        b.radius = in.coordinate();
        b.rgba = static_cast<std::uint32_t>(in.read());
        b.minimum_size = in.scalar();
        b.aspect = in.scalar();
        const auto flags = in.read();
        b.pressure_size = flags != 0;
        const auto n = in.read();
        if (flags > 1 || !detail::valid(b) || !n || n > budget || length != 32 + 24*n) return false;
        budget -= n;
        for (std::size_t i = 0; i < n; ++i) {
            Sample s{{in.coordinate(), in.coordinate()}, in.scalar(), in.scalar()};
            if (!(i == 0 ? doc.begin(b, s) : doc.append(s))) return false;
        }
        doc.commit();
    }
    output = std::move(doc);
    return true;
}

} // namespace mlt::mlta
