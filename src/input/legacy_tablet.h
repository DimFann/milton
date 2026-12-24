#pragma once

#include "tablet.h"

namespace mlt {

// Convert the existing Windows Ink, Wintab and XInput packet queue in arrival order.
inline void legacy_tablet_frame(const EasyTabInfo& source, Uint64 timestamp, TabletFrame& out)
{
    static_assert(EASYTAB_PACKETQUEUE_SIZE <= TabletFrame::capacity, "Tablet frame too small");
    out.timestamp_ns = timestamp;
    out.proximity = source.PenInProximity != 0;
    out.orientation = source.Orientation.Altitude;
    out.down = (source.Buttons & EasyTab_Buttons_Pen_Touch) != 0;
    out.lower = (source.Buttons & EasyTab_Buttons_Pen_Lower) != 0;
    out.upper = (source.Buttons & EasyTab_Buttons_Pen_Upper) != 0;
    out.tilt_degrees = source.TiltAngleDeg;
    out.has_tilt = source.TiltValid != 0;
    out.count = source.NumPackets;
    if (out.count < 0 || out.count > EASYTAB_PACKETQUEUE_SIZE) out.count = 0;
    for (int i = 0; i < out.count; ++i) {
        out.points[i] = {source.PosX[i], source.PosY[i], source.Pressure[i],
                         source.PacketTiltAngle[i], source.PacketTiltValid[i] != 0};
    }
}

} // namespace mlt
