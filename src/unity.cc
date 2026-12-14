// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#include "brush_library.h"
#include "canvas/StrokeList.cc"
#include "app/bindings.cc"
#include "canvas/canvas.cc"
#include "canvas/bitmap_tip.cc"
#include "canvas/speckle.cc"
#include "canvas/color.cc"
#include "render/gl_helpers.cc"
#include "ui/gui.cc"
#include "ui/localization.cc"
#include "support/memory.cc"
#include "app/milton.cc"
#include "canvas/selection/selection.cc"
#include "persistence/persist.cc"
#include "app/flight_video.cc"
#include "support/profiler.cc"
#include "render/renderer.cc"
#include "app/sdl_milton.cc"
#include "support/utils.cc"
#include "canvas/vector.cc"

#if defined(_WIN32)
    #include "platform/platform_windows.cc"
#elif defined(__linux__)
    #include "platform/platform_unix.cc"
    #include "platform/platform_linux.cc"
#elif defined(__MACH__)
    #include "platform/platform_unix.cc"
    #include "platform/platform_mac.mm"
#endif
#if !defined(TESTING)
    #if defined(_WIN32)
       #include "platform/platform_main_windows.cc"
    #elif defined(__linux__)
//       #include "platform_main_unix.cc"
//       #include "platform_main_linux.cc"
    #elif defined(__MACH__)
       // #include "platform_main_unix.cc"
    #endif
#else // TESTING
   #include "tests/tests.cc"
#endif

#include "support/third_party_libs.cc"
