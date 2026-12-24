#pragma once
#include "integration/sdl3/backend.h"

static bool tablet_preference(bool save, bool legacy = false);
static mlt::GraphicsBackend load_backend_preference();
static bool save_backend_preference(mlt::GraphicsBackend backend);
