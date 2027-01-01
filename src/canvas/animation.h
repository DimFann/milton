// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "canvas_state.h"
#include <map>
#include <memory>
#include <vector>

namespace animation {
struct Block
{
    int start, end; // Exclusive end, in grid cells.
    bool filled;
    bool selected = false;
    bool anchor = false;
    int drag_index = -1; // Stable across preview sorting and swaps.
    int cel = 0;
};
}
using AnimationBlock = animation::Block;
using AnimationRow = std::vector<AnimationBlock>;
using AnimationRows = std::vector<std::shared_ptr<const AnimationRow>>;

struct OnionSettings
{
    static constexpr int limit = 8;
    bool enabled = false;
    int previous = 1, next = 1;
    v3f previous_color = {0.12f,0.46f,1.f};
    v3f next_color = {1.f,0.82f,0.05f};

    bool operator==(const OnionSettings& other) const
    {
        return enabled == other.enabled && previous == other.previous && next == other.next &&
               previous_color == other.previous_color && next_color == other.next_color;
    }
};

struct AnimationSettings
{
    OnionSettings onions;
    int length = 120; // Editable grid can extend beyond playback.
    enum { MinZoomPercent = 60, MaxZoomPercent = 500 };
    float zoom = 2.0f;
    int playback_start = 0;
    int playback_end = 24; // Exclusive end, also the last one-based frame number.
    int new_length = 3;
    int layer = -1;
    int frame = 0;
    int edit_cell = 0; // Layer cells remain editable outside the playback range.
    int fps = 12;
    bool loop = true;
    float scroll_x = 0, scroll_y = 0; // In cells and unexpanded rows.

    // Both boundaries fit in the existing 32-bit history payload.
    int range_value() const { return (playback_start << 16) | playback_end; }

    bool same_controls(const AnimationSettings& other) const
    {
        return onions == other.onions && zoom == other.zoom && playback_start == other.playback_start &&
               playback_end == other.playback_end && new_length == other.new_length &&
               fps == other.fps && loop == other.loop;
    }
};

struct AnimationDocument : AnimationSettings
{
    std::map<int, AnimationRow> keys;
};

// Keep history indices and immutable row snapshots together for async saves.
struct AnimationSave : AnimationDocument
{
    std::map<int,int> static_cels;
    std::vector<HistoryElement> history;
    AnimationRows undo_rows;
};
