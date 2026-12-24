#pragma once

#include <SDL3/SDL.h>
#include <cmath>
#include "tablet.h"

namespace mlt {

struct PenSample {
    SDL_PenID device;
    Uint64 timestamp;
    float x, y, pressure, tilt_x, tilt_y, rotation;
    SDL_PenInputFlags buttons;
    Uint32 axes;
    bool proximity;
};

// One active pen per viewport. SDL delivers position and axis updates separately.
struct SDL3Pen {
    PenSample sample{};

    void frame(Uint32 type, mlt::TabletFrame& out) const {
        if (!sample.proximity) {
            out = {};
            return;
        }
        out.has_tilt = false;
        out.tilt_degrees = 0;
        out.proximity = true;
        out.timestamp_ns = sample.timestamp;
        out.down = (sample.buttons & SDL_PEN_INPUT_DOWN) != 0;
        out.lower = (sample.buttons & SDL_PEN_INPUT_BUTTON_1) != 0;
        out.upper = (sample.buttons & SDL_PEN_INPUT_BUTTON_2) != 0;
        out.orientation = (sample.buttons & SDL_PEN_INPUT_ERASER_TIP) ? -1 : 1;
        if (sample.tilt_x * sample.tilt_x + sample.tilt_y * sample.tilt_y > 25.0f) {
            out.tilt_degrees = std::atan2(sample.tilt_y, sample.tilt_x) * 57.29578f;
            out.has_tilt = true;
        }
        // Pressure can reset after tip-up. Keep the axis value for the
        // next contact, but only motion should reposition a hovering pen.
        out.count = type == SDL_EVENT_PEN_MOTION || type == SDL_EVENT_PEN_DOWN
                 || (out.down && type == SDL_EVENT_PEN_AXIS && last_axis == SDL_PEN_AXIS_PRESSURE);
        if (out.count) {
            float pressure = (sample.axes & (1u << SDL_PEN_AXIS_PRESSURE)) ? sample.pressure : 1.0f;
            out.points[0] = {int(sample.x), int(sample.y), pressure, out.tilt_degrees, out.has_tilt};
        }
    }

    SDL_PenAxis last_axis{};

    bool process(const SDL_Event& event, SDL_WindowID window) {
        if (event.type < SDL_EVENT_PEN_PROXIMITY_IN || event.type > SDL_EVENT_PEN_AXIS)
            return false;
        const auto& pen = event.pproximity;
        if (pen.windowID && pen.windowID != window) return false;
        if (sample.device && sample.device != pen.which) return false;
        if (event.type == SDL_EVENT_PEN_PROXIMITY_OUT) {
            sample = {};
            return true;
        }
        sample.device = pen.which;
        sample.timestamp = pen.timestamp;
        sample.proximity = true;
        if (event.type == SDL_EVENT_PEN_PROXIMITY_IN) {
            sample.buttons = pen.pen_state;
            return true;
        }

        sample.x = event.pmotion.x;
        sample.y = event.pmotion.y;
        sample.buttons = event.pmotion.pen_state;
        if (event.type == SDL_EVENT_PEN_AXIS) {
            last_axis = event.paxis.axis;
            const float value = event.paxis.value;
            switch (event.paxis.axis) {
                case SDL_PEN_AXIS_PRESSURE: sample.pressure = value; break;
                case SDL_PEN_AXIS_XTILT: sample.tilt_x = value; break;
                case SDL_PEN_AXIS_YTILT: sample.tilt_y = value; break;
                case SDL_PEN_AXIS_ROTATION: sample.rotation = value; break;
                default: return false;
            }
            sample.axes |= 1u << event.paxis.axis;
        }
        return true;
    }
};

} // namespace mlt
