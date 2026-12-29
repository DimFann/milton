Milton File (.MLT) format v1
============================

The MLT header stores a magic number and a format version. The version is
normally the Milton minor version; experimental readers can support a newer
format without making it the default for new files.

The files under `src/persistence/` and `src/persistence/persist.h`, specifically
the `milton_save` and `milton_load` functions, serve as
documentation for the file format. If this is not enough, please contact me at
bigmonachus@gmail.com

The color history keeps five swatches in the main file body for older readers.
Newer saves append an optional `HST1` footer (four-byte tag, followed by five
RGBA `float32` swatches) for the additional colors.

Stroke flag bit 5 enables Preserve opacity: the stroke's colour blends over the
layer normally, but the resulting alpha is capped at max(existing, stroke).
Older files with this bit set use the same rendering. Bit 6 denotes blur.
Bit 10 on a blur stroke selects spectral pigment mixing.
No stroke layout or file-format version change is required.

### Legacy isolated layer merges (MLT versions 11 through 19)

After each layer's effect records, an `int32` group count precedes records
containing an `int32` ID, `int32` parent ID (zero for roots), `float32`
opacity, `int64` effect count and the effects. One `int32` group ID per
stroke follows. IDs must be unique and positive. Parents precede children.
The legacy reader checks for at most 4,096 groups and 64 levels. It
converts valid records to the version 20 operation order in memory.
Versions through 10 have no groups.

### Background color history (MLT minor version 12)

After the `HST1` picker footer, version 12 stores a `BGH1` tag, an `int32`
count, and that many pairs of RGB `float32` colors (before and after). Background
history entries index these pairs using the existing history record's layer ID
field. Undo history is saved; redo remains session-only as before. Older files
have no background color history, and older versions cannot open version 12.

### Per-sample tilt (MLT minor version 13)

After each stroke's layer ID, version 13 stores an `int32` angle count, followed
by that many canvas-space `float32` angles in radians. The count is zero for a
fixed tip or equals the stroke's point count. Older strokes retain their fixed
brush axis. Older Milton versions cannot open version 13 files.

### Wide brushes and coordinate resolution (MLT version 14)

Version 14 adds a `uint32` coordinate-resolution factor immediately after the
magic number and version. Factor 1 stores legacy canvas units; factor 256 stores
deep-zoom units, where the same artwork uses 256 times larger coordinates, radii,
view scale and blur `original_scale`. The view scale must be between 4 and
`INT32_MAX`. Other factors are rejected. New drawings use factor 256. Saves use version 14 unless a feature
requires a later format.

When Milton opens a legacy drawing (version 13 or older, or factor 1), it offers
to upgrade it. Before converting, it writes a byte-identical backup next to the
file as `<name>.pre-deep-zoom.mlt` (or `-2` to `-99` if that name holds a
different file). Geometry is converted in memory and written as version 14 or later,
factor 256 on the next save. If the user declines, the backup fails, or any
value would overflow, the drawing opens unchanged in legacy mode with the old
zoom limits and keeps its original format when saved.

Each brush record has an `int32` size of 68 followed by a packed record: an
`int64` radius and the remaining version-13 brush fields in the same order and
types. The tool-brush array includes all five tools, including blur, followed
by their five `int32` screen-space sizes. Stroke point, tilt, group, effect,
and history records retain their version-13 layouts. Versions through 13 keep
their original 32-bit brush records and three saved tool brushes.

### Rounded rectangle brush corners (MLT version 18)

Version 18 appends a float32 corner-radius fraction to each brush record, increasing its size from 68 to 72 bytes. Zero preserves the original rectangular profile. Positive values are relative to the shorter half-extent. A version-18 canvas without bitmap tips has an empty BTP1 footer.

### Embedded bristle maps (version 19)

Bristles are one master stroke (brush shape 2), with the ordinary points, pressure,
optional tilt angles, brush controls and clip mask. Strands are expanded only for
rendering, not saved as separate strokes. Selection and undo operate on the master.
No external tip file or brush-library entry is needed to reopen or export it.

Version 19 retains the version-18 brush layout and requires both BTP1 (possibly
empty) and SPK1 footers. SPK1 contains a `uint32` map count (1-4096), followed by
each map: `int32` tip count (1-64) and that many five-`int32` records
`x, y, radius, minor, angle`. A `uint64` reference count follows, then records
`int32 layer ID, int64 stroke index, uint32 map index`. Every bristle stroke
must have exactly one reference. Only used maps are saved, shared across strokes.
Duplicate references, invalid maps, missing footers and references to other brush
shapes are rejected. Older applications reject version 19 rather than misrendering it.

The import format is whitespace-separated ASCII. `SPKL 1` accepts
`circle x y radius`; `SPKL 2` also accepts `ellipse x y radius minor angle`.
Coordinates and radii are integer thousandths of the master radius. Y increases
downward; angles are clockwise degrees from -360 to 360. There must be 1-64 tips.
The major radius is 1-1000; an ellipse's minor radius is positive, no larger than
the major radius, and at least 1/20 of it. Each tip's enclosing circle must fit
inside the unit brush disk. Circles store zero minor radius and angle.
The import limit is 8192 bytes. See [the ellipse example](patterns/bristle.spkl)
and [the circle example](patterns/four-circles.spkl).

Select Bristle in the pen's Brush type control, then Import SPKL. Aspect compresses
the layout's Y offsets; individual tips retain their own aspect. Angle and pen tilt
rotate the layout and its ellipses together. Presets save their map independently
of the currently imported map. Bristles apply to the freehand pen; primitive tools
continue to use ordinary solid strokes. Brush-library version 5 extends version 4 with the
active map followed by one map per bristle preset, using the same binary tip records.

### Isolated merge operations (MLT version 20)

A layer with isolated paint requires version 20. Older builds reject this
version. Autosave pauses when opening an older file that still needs
isolation after conversion. Save a separate copy to retain compatibility.

After each layer's effects, write an `int32` operation count, followed by
that many records in postfix order. Each record contains its consecutive
`int32` ID starting at 1, an `int32` span, `float32` opacity in [0, 1],
an `int64` effect count and the existing effect records. A span counts
immediately preceding records consumed by this operation. It must cover
whole results. A span of zero starts with transparent paint.

One `int32` operation ID per saved stroke follows the records. Composite
the inputs in order, draw that ID's strokes in storage order, apply its
effects and opacity once, then make the result available to later operations.
Composite the remaining results in order and draw ID zero strokes on top
before applying the layer's own effects and opacity. An eraser inside a
range leaves earlier independent results intact. A new eraser acts on
the combined paint. Merge Down still clears undo and pauses autosave.

Brush records and footers follow version 19. With no embedded bristles,
the required SPK1 footer has zero maps and zero references.

### Experimental coordinate frames (MLT version 21)

In a deep-resolution drawing choose **Canvas → Infinite zoom (experimental)**.
Wheel, pinch and drag zoom share the cursor anchor. Home returns to the
original frame. A bookmark captures both the local view and the frame.
Crossing a level or rebasing a long pan activates version 21 on save.
Before replacing an older MLT, Milton keeps a byte-identical
`<name>.pre-frames.mlt` beside it, numbering conflicting backups.
Older builds reject version 21. Larger drawings may use the compact
MLT 22 wrapper around this layout.

New deep-resolution drawings enable infinite zoom by default. Opening a
drawing without frames keeps its existing coordinate layout until the
first zoom or pan that needs a new frame. By default Milton asks before
that transition. Choosing **Keep bounded** suppresses further prompts
until the drawing is reopened or infinite zoom is enabled from the Canvas
menu. **Settings > Navigation** controls the default for new drawings and
whether existing drawings can upgrade automatically. Drawings saved with
frames always retain infinite zoom support.

Use a copy for experiments. Moving the camera preserves the original
samples. Editing a projected stroke can replace samples with coordinates
rounded to the current frame. Return to the drawing's original scale
before reshaping details, especially when Liquefy adds new samples.
At extreme zoom, multi-sample soft and bristle strokes can still render
incorrectly. Filtered previews may carry across zoom boundaries while
the renderer prepares the full view.

The layout extends version 20 with the following fields. Coordinates in a
frame represent `origin + local * 4096^level` on each axis. Radii use the
same scale without the origin. Painting order and layer membership are
independent of frame membership.

* Immediately after the layer count and layer GUID, two uint32 values give
  the frame count and current frame index. Frame zero has origin (0,0)
  and level zero. Each frame begins with an int32 level, followed by X and
  Y. Each axis is a uint32 count followed by strictly ascending pairs of
  int32 power and nonzero int32 digit in [-2048,2047]. Sum
  `digit * 4096^power` to recover the coordinate. Limits are 1,048,576
  frames and 4,194,304 digit pairs across the table.
* A uint32 frame index precedes each stroke brush, each unique MSK2 mask
  record and each flight-path keyframe. The three reserved bytes of each
  bookmark contain the little-endian frame index. All indices are zero based.
* Each layer or group blur appends int32 source level and int32 source
  scale after the kernel size. Zero source scale uses the current frame.
* When perspective controls use another grid, the perspective footer
  uses metadata version 2. Its records contain source coordinates and
  the payload ends with one uint32 frame index for the active state,
  then one per mode and one per named guide, in record order. Version 1
  stores controls in the current grid. Earlier experimental readers can
  skip the version 2 payload, losing guide metadata if they resave it.
* Samples, pressure, tilt and mask vertices keep their existing layouts.
  Saving uses the original local samples and discards unreferenced frames.
  GPU masks generated to show large brush edges are transient.

### Retired bitmap tips (MLT versions 15–19)

The reader validates the legacy `BTP1` footer and skips its coverage bytes.
Versions 15–17 require a nonempty footer. Versions 18 and 19 retain the
footer for layout compatibility. New saves in these versions write zero
tips and zero references.

The footer contains a uint32 tip count, then two uint32 dimensions and
one byte per pixel for each tip. A uint64 reference count follows. Each
reference contains an int32 layer ID, int64 stroke index, uint32 tip index
and float64 starting phase. Version 16 adds a float32 spacing percentage.
Version 17 adds an int64 drawing scale.

After all indexed footers have been read, Milton warns if any strokes
will be removed. It drops referenced strokes, matching undo entries and
the cached preview. Matching starts at the end of each layer because a
merge can leave only a suffix of the original history. Unrelated layer
and background entries keep their order.

## Archived MLTA framework draft, version 2

Milton opens and saves MLT. The experimental MLTA export command has
been retired. This section documents copies made with earlier builds.
The example codec reads versions 1 and 2 and writes version 2. To view
an existing copy, run `minimal_canvas opengl drawing.mlta` or
`minimal_canvas vulkan drawing.mlta`.

The draft excludes bitmap tips, merged groups and multiple active effects
on one layer. Soft tips, translucent strokes, bristle overlap and blur can
render differently in the example. Keep the original MLT file.

### Encoding

The eight-byte header contains ASCII `MLTA` and the little-endian u32 version.
Each chunk has a four-byte ASCII tag, a u32 payload length in bytes and
the payload with no padding. All numbers are little-endian. Floating point
values are IEEE 754 binary32. Coordinates are signed 64-bit integers.
Unknown chunks are skipped. An invalid document leaves the destination
document and presentation unchanged. Undo and preview state stay in memory.

### Version 2 chunks

- `LAYR` defines a layer in bottom-to-top order. The payload contains a
  unique u32 ID, u32 flags (bit 0 visible, bit 1 active), f32 opacity in
  [0, 1], i64 nonnegative blur radius and up to 65535 bytes of name text.
  Layers precede strokes, with exactly one active layer and at most 4096 layers.
- `VIEW` optionally stores the saved viewport. Its 52 bytes contain the
  canvas center x and y, pixel anchor x and y, and units per pixel as
  five i64 values, followed by f32 rotation in radians, u32 horizontal
  mirror (0 or 1) and u32 background RGBA.
- `STRK` begins with a u32 layer ID, u32 mode (0 paint, 1 erase, 2 cut,
  3 blur, 4 spectral blur, 5 fill), then f32 hardness, minimum opacity
  and corner radius fractions. A u32 tip count precedes up to 64 bristle
  records. Each holds five signed 32-bit integers for x, y, major radius,
  minor radius and angle. Distances use thousandths of the brush radius.
  Angles are degrees. A zero minor radius indicates a circle.
  Next comes a u32 mask count and up to eight polygons. Each has a u32
  inversion flag (0 or 1), u32 vertex count (at least three) and i64 x,y
  pairs. Intersect the masks using the even-odd rule for each polygon.
  Fill requires at least one mask. The common stroke record follows.

### Common stroke record

Version 1 uses this record alone for each `STRK` on a single implicit layer.

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | u32 | Tip, 0 round, 1 rectangle, 2 bristle, 3 speckle |
| 4 | i64 | Positive radius in canvas units |
| 12 | u32 | Straight color, most significant byte red, then green, blue, alpha |
| 16 | f32 | Minimum size fraction in [0, 1] |
| 20 | f32 | Aspect ratio in (0, 1] |
| 24 | u32 | Bit 0 pressure sizing, bit 1 preserve opacity (version 2) |
| 28 | u32 | Nonzero sample count |

Each 24-byte sample has i64 x, i64 y, f32 pressure in [0, 1] and a finite
f32 tilt angle in radians. The decoder permits at most 1,048,576 strokes
and 8,388,608 samples including mask vertices.
