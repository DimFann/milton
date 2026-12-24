#include "bitmap_tip.h"
#include "milton.h"

static SDL_AtomicInt g_bitmap_tip_serial;

size_t
bitmap_tip_size(u32 width, u32 height)
{
    if ( width > BITMAP_TIP_MAX_DIMENSION || height > BITMAP_TIP_MAX_DIMENSION ) { return 0; }
    return (size_t)width * height;
}

BitmapTip*
canvas_bitmap_tip(CanvasState* canvas, u32 width, u32 height, const u8* pixels)
{
    const size_t size = bitmap_tip_size(width, height);
    if ( !size || !pixels ) { return nullptr; }
    for (BitmapTip* tip : canvas->bitmap_tips) {
        if ( tip->width == width && tip->height == height && memcmp(tip->pixels, pixels, size) == 0 ) {
            return tip;
        }
    }
    if ( canvas->bitmap_tips.count >= BITMAP_TIP_MAX_COUNT
         || size > BITMAP_TIP_MAX_BYTES - canvas->bitmap_tip_bytes ) {
        return nullptr;
    }

    BitmapTip* tip = (BitmapTip*)malloc(sizeof(*tip) + size);
    if ( !tip ) { return nullptr; }
    SDL_SetAtomicInt(&tip->refs, 1);
    tip->serial = (u32)SDL_AddAtomicInt(&g_bitmap_tip_serial, 1) + 1;
    tip->width = width;
    tip->height = height;
    tip->pixels = (const u8*)memcpy(tip + 1, pixels, size);
    push(&canvas->bitmap_tips, tip);
    canvas->bitmap_tip_bytes += size;
    return tip;
}

void
bitmap_tip_retain(BitmapTip* tip)
{
    if ( tip ) { SDL_AtomicIncRef(&tip->refs); }
}

void
bitmap_tip_release(BitmapTip* tip)
{
    if ( tip && SDL_AtomicDecRef(&tip->refs) ) { free(tip); }
}
