const StrokeMask*
selection_export_region(const Milton* milton)
{
    return milton->selection->region;
}

bool
selection_export_bounds(CanvasView* view, const StrokeMask* region, Rect* bounds)
{
    if ( !region || region->count < 3 ) { return false; }

    Rect raster = {};
    raster.left = raster.top = INT32_MAX;
    raster.right = raster.bottom = INT32_MIN;
    for ( i32 i = 0; i < region->count; ++i ) {
        SelOverlayPoint point;
        if ( !sel_overlay_project_canvas(view, region->points[i], &point, false)
             || point.x < INT32_MIN || point.x > INT32_MAX
             || point.y < INT32_MIN || point.y > INT32_MAX ) {
            return false;
        }
        raster.left = min(raster.left, (i64)floor(point.x));
        raster.top = min(raster.top, (i64)floor(point.y));
        raster.right = max(raster.right, (i64)ceil(point.x));
        raster.bottom = max(raster.bottom, (i64)ceil(point.y));
    }
    *bounds = raster;
    return raster.left < raster.right && raster.top < raster.bottom;
}

void
selection_clip_export(CanvasView* view, const StrokeMask* region, Rect bounds,
                      v2i resolution, u8* pixels, v4f background, i32 first_row, i32 rows)
{
    std::vector<SelOverlayPoint> polygon(region->count);
    i32 width = resolution.w;
    i32 height = rows<0 ? resolution.h : rows;
    double scale_x = width / (double)(bounds.right - bounds.left);
    double scale_y = resolution.h / (double)(bounds.bottom - bounds.top);
    u8 rgba[4];
    for ( int channel = 0; channel < 4; ++channel ) {
        rgba[channel] = (u8)lroundf(clamp(background.d[channel], 0.0f, 1.0f) * 255.0f);
    }
    auto fill_span = [&](u8* row, i32 start, i32 end) {
        for ( i32 x = start; x < end; ++x ) {
            memcpy(row + (size_t)x * 4, rgba, sizeof(rgba));
        }
    };

    for ( i32 i = 0; i < region->count; ++i ) {
        if ( !sel_overlay_project_canvas(view, region->points[i], &polygon[i], false) ) {
            for ( i32 y = 0; y < height; ++y ) {
                fill_span(pixels + (size_t)y * width * 4, 0, width);
            }
            return;
        }
        polygon[i].x = (polygon[i].x - bounds.left) * scale_x;
        polygon[i].y = (polygon[i].y - bounds.top) * scale_y;
    }

    std::vector<double> crossings;
    crossings.reserve(polygon.size());
    for ( i32 y = 0; y < height; ++y ) {
        double sample_y = first_row + y + 0.5;
        crossings.clear();
        for ( i32 i = 0, j = region->count - 1; i < region->count; j = i++ ) {
            const SelOverlayPoint& a = polygon[j];
            const SelOverlayPoint& b = polygon[i];
            if ( (a.y > sample_y) != (b.y > sample_y) ) {
                crossings.push_back(a.x + (b.x - a.x) * ((sample_y - a.y) / (b.y - a.y)));
            }
        }
        // Lasso contours use even-odd fill, including holes linked by doubled-back edges.
        std::sort(crossings.begin(), crossings.end());
        u8* row = pixels + (size_t)y * width * 4;
        i32 outside_start = 0;
        for ( size_t i = 0; i + 1 < crossings.size(); i += 2 ) {
            i32 start = (i32)min(max(ceil(crossings[i] - 0.5), 0.0), (double)width);
            i32 end = (i32)min(max(ceil(crossings[i + 1] - 0.5), 0.0), (double)width);
            fill_span(row, outside_start, start);
            outside_start = end;
        }
        fill_span(row, outside_start, width);
    }
}
