#pragma once

#include "canvas/scene.h"
#include <SDL3/SDL.h>

namespace mlt {

enum class TileFailure {
    none, cancelled, commands, density, workspace, allocation, transfer, submission, geometry
};

struct TileReport {
    TileFailure reason{};
    Viewport camera{};
    Bounds world{};
    std::uint64_t revision=0;
    int x=0,y=0,width=0,height=0,margin=0;
    std::size_t command_bytes=0,peak_dabs=0,mask_points=0,filters=0;
    Uint64 elapsed_ns=0;

    bool can_split() const {
        return reason==TileFailure::commands || reason==TileFailure::density
            || reason==TileFailure::workspace || reason==TileFailure::allocation;
    }
    const char* label() const {
        switch (reason) {
        case TileFailure::cancelled: return "cancelled";
        case TileFailure::commands: return "command_budget";
        case TileFailure::density: return "bin_density";
        case TileFailure::workspace: return "workspace_budget";
        case TileFailure::allocation: return "gpu_allocation";
        case TileFailure::transfer: return "transfer_map";
        case TileFailure::submission: return "submission";
        case TileFailure::geometry: return "invalid_geometry";
        default: return "none";
        }
    }
};

} // namespace mlt
