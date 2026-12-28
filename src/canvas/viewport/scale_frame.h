// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "viewport.h"
#include <map>

namespace mlt::experimental {

// A local unit is 4096^level world units. Keep the exponent wider internally
// for carries and products. Only the camera and shared origins need digits.
class Axis {
    using Power = std::int64_t;
    static constexpr int radix = 4096;
    std::map<Power, int> digits;

    void accumulate(Power power, std::int64_t value)
    {
        while (value) {
            // Split before adding so both signed 64-bit endpoints are valid.
            int low = int(std::uint64_t(value) & (radix-1));
            int digit = digits[power] + low;
            value = (value - low) / radix;
            // Canonical range [-2048, 2047] avoids a long borrow across gaps.
            if (digit >= radix/2) { digit -= radix; ++value; }
            if (digit) digits[power] = digit;
            else digits.erase(power);
            ++power;
        }
    }

public:
    void add(std::int32_t level, std::int64_t units) { accumulate(level, units); }
    const auto& components() const { return digits; }
    double relative(std::int64_t level) const
    {
        double result = 0;
        for (auto [power, digit] : digits) {
            Power gap = power - level;
            if (gap > 84) return sign() * HUGE_VAL;
            if (gap >= -90) result += std::ldexp(double(digit), int(12*gap));
        }
        return result;
    }
    std::size_t occupied() const { return digits.size(); }
    bool operator==(const Axis& other) const { return digits == other.digits; }

    Axis operator-(const Axis& other) const
    {
        Axis result = *this;
        for (auto [power, digit] : other.digits) result.accumulate(power, -digit);
        return result;
    }

    // Binary coefficients from the transform handles are exact dyadic
    // rationals. Split the significand into radix digits before multiplying.
    Axis scaled(double coefficient) const
    {
        Axis result;
        if (!coefficient || !std::isfinite(coefficient)) return result;
        int exponent;
        double fraction = std::frexp(coefficient,&exponent);
        int shift = (exponent-53)%12;
        if (shift<0) shift += 12;
        Power power = (exponent-53-shift)/12;
        auto bits = std::int64_t(std::ldexp(fraction,53));
        while (bits) {
            auto chunk = (bits%radix)*(1<<shift);
            if (chunk) for (auto [i,d] : digits) result.accumulate(i+power,d*chunk);
            bits /= radix;
            ++power;
        }
        return result;
    }

    Axis operator+(const Axis& other) const
    {
        Axis result = *this;
        for (auto [power, digit] : other.digits) result.accumulate(power,digit);
        return result;
    }

    // Caller subtracts the camera first. Distant points need clipping in
    // frame space. Never convert an unbounded absolute address to double.
    bool local(std::int32_t level, double& out) const
    {
        double result = 0;
        for (auto [power, digit] : digits) {
            Power gap = power - level;
            if (gap > 4) return false;
            if (gap < -90) continue; // Below the smallest double even at |digit| = 2048.
            result += std::ldexp(double(digit), int(12 * gap));
        }
        if (std::abs(result) > Viewport::local_limit) return false;
        out = result;
        return true;
    }

    // Exact reference operations for checking curved edges at extreme zoom.
    Axis operator*(const Axis& other) const
    {
        Axis result;
        for (auto [i, a] : digits)
            for (auto [j, b] : other.digits) result.accumulate(i+j, a*b);
        return result;
    }

    Axis squared() const { return (*this)*(*this); }

    int sign() const
    {
        return digits.empty() ? 0 : (digits.rbegin()->second > 0 ? 1 : -1);
    }
};

struct Position {
    Axis x, y;
    bool operator==(const Position& other) const { return x == other.x && y == other.y; }
};

struct ScaleFrame {
    Position origin;
    std::int32_t level = 0;

    Position at(Point offset) const
    {
        Position result = origin;
        result.x.add(level, offset.x);
        result.y.add(level, offset.y);
        return result;
    }
};

// Pixel offsets are relative to screen center. The integer multiplier lets
// the camera move between levels without changing the stroke's local grid.
class ScaleCamera {
    ScaleFrame frame;
    std::uint32_t units = 1;

    Point offset(std::int32_t x, std::int32_t y) const
    {
        return {std::int64_t(x)*units, std::int64_t(y)*units};
    }

public:
    Position at(std::int32_t x, std::int32_t y) const { return frame.at(offset(x,y)); }
    void pan(std::int32_t x, std::int32_t y) { frame.origin = at(x,y); }

    bool zoom_at(std::int32_t x, std::int32_t y, std::int32_t level, std::uint32_t scale)
    {
        if (!scale) return false;
        frame.origin = at(x,y);
        frame.level = level;
        units = scale;
        Point delta = offset(x,y);
        frame.origin.x.add(level, -delta.x);
        frame.origin.y.add(level, -delta.y);
        return true;
    }

    bool project(const Position& point, double& x, double& y) const
    {
        double dx, dy;
        if (!(point.x-frame.origin.x).local(frame.level, dx) ||
            !(point.y-frame.origin.y).local(frame.level, dy)) return false;
        x = dx/units;
        y = dy/units;
        return true;
    }
};

} // namespace mlt::experimental
