# Deep zoom implementation plan

## Outcome

Drawings can be zoomed and drawn on 256x closer than before. Older drawings
keep their appearance, and drawings that cannot be converted safely still open.

Done means: a copy of the supplied drawing opens, renders identically at its
old views, accepts pen/eraser/blur strokes at the new closest zoom, and
survives save and reload with identical vector data and pixels.

## Design

- A document has a coordinate resolution: `1` (legacy) or `256` (deep).
  Canvas units per pixel (`CanvasView::scale`) keep their meaning, so deep
  documents simply use 256x more units for the same artwork.
- Zoom limits depend on the document: the minimum scale stays 4; the default
  and maximum scales are multiplied by the resolution. A deep document's
  closest zoom is therefore 256x closer than a legacy one's, while its farthest
  zoom covers the same area as before. The zoom readout uses six decimal places
  so it remains nonzero at the closest supported zoom. New documents and Reset
  Zoom use the "Default zoom level" setting (readout value, default 2), which
  is converted to a scale with `milton_initial_scale`.
- Brush sizes are screen pixels (`radius = size * scale`) and stroke input is
  raster-space, so tools behave the same at equivalent zooms.
- New documents are deep and are saved as version 14 with factor 256.
- Opening a legacy file (version <= 13, or version 14 with factor 1) asks to
  upgrade it. On acceptance, a backup of the original file is written first,
  then the checked converter (`rescale_loaded_legacy_canvas`) multiplies all
  geometry by 256. Declining, a failed backup or out-of-range geometry opens
  the drawing in legacy mode: old zoom limits, saved in its original format,
  with a visible warning and "(legacy zoom)" shown next to the zoom level.

## Status

Implemented: deep zoom is enabled for new and upgraded documents.

1. Done: runtime resolution and zoom limits: per-document minimum/default/maximum
   scale used by wheel, drag, menu, peek-out, optimizer and zoom label.
2. Done: persistence: accept and save version 14 with factor 256; new documents use
   it; legacy documents keep their format.
3. Done: load-time migration with prompt, backup and warned legacy fallback.
4. Done: end-to-end test on a copy of the supplied drawing (`--migration-canvas`):
   old-view pixel equivalence after migration (0 LSB), pen/eraser/blur at scale 4
   (deep), undo/redo, save/reload vector and pixel equality; headless legacy fallback
   and new-document defaults (`--deep-zoom-documents`).
5. Done: format documentation, regression suites, rebuild.

## Existing groundwork

64-bit points, radii and camera; double-precision CPU transforms; GPU
rebasing near the camera with guarded long-segment clipping and floating-point
shader pan offsets (no signed 32-bit narrowing at distant zooms); checked raster
conversions for drawing, navigation, export and selection; 64-bit layer blur
kernels; the checked two-phase converter; and the version-14 codec.

## Known limitations (not blockers)

These cases already exist at legacy resolution, and are rejected with a
warning or degrade only in extreme geometry:

- Edges of enormous brushes at extreme zoom use single-precision GPU math.
- Changing-tilt rectangular segments that cross shader orientation bands are
  not clipped, so they can lose precision when very long relative to the view.
- Selection overlays and lasso operations spanning more than about 2^40 canvas
  units are omitted or rejected with a warning.
