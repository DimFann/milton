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

### Isolated layer merges (MLT minor version 11)

Merge Down exposes one layer while retaining the original vector strokes in
ordered compositing groups. Each group retains its original opacity and effects;
its historical erasers only affect that group's paint. Groups can contain earlier
merges. New strokes belong to group zero and act on the combined result.

After each layer's existing effect records, version 11 writes an `int32` group
count followed by preorder group records: `int32` ID, `int32` parent ID (zero for
root groups), `float32` opacity, `int64` effect count, and effects in the existing
effect-record format. One `int32` group ID per saved stroke follows the records.
IDs must be unique and positive, parents must precede children, and all nonzero
stroke group IDs must exist. Limits are 4,096 groups per layer and 64 levels.
Older canvases load with no groups; version 10 and older readers reject version 11.

The merged layer's opacity starts at 100%; its original opacities and effects
remain inside the groups. Merge still clears undo/redo and pauses autosave until
an explicit save. Cleanup retains grouped layers. Optimization retains their
paint but can remove erasers proved not to touch earlier paint in their group
or its descendants. Grouped layers
use full replay on the rendering worker, including the blur-prefix cache, rather
than the per-layer tile cache. Unmodified full-opacity groups reuse their exact
child composite to avoid low-alpha rounding changes, including in transparent
exports. The paint-prefix cache is used when drawing on the combined result.
Merging preserves vectors, not a raster snapshot, and should not be treated as a
redraw-cost optimization.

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
`INT32_MAX`. Other factors are rejected. New drawings are saved as version 14
with factor 256.

When Milton opens a legacy drawing (version 13 or older, or factor 1), it offers
to upgrade it. Before converting, it writes a byte-identical backup next to the
file as `<name>.pre-deep-zoom.mlt` (or `-2` to `-99` if that name holds a
different file). Geometry is converted in memory and written as version 14,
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

### Bitmap tips (MLT version 15)

Version 15 introduced bitmap strokes and retains the version-14 main
records. A required `BTP1` footer stores a `uint32` tip count, then each
tip's width and height as `uint32` values and its row-major 8-bit coverage
pixels. A `uint64` reference count follows, with each record storing the
`int32` layer ID, `int64` stroke index, `uint32` zero-based tip index,
and `float64` starting dab phase as a fraction of one spacing interval.
Only referenced tips are written. Tips are shared across strokes, and the
existing brush record supplies the orientation, radius, and pressure options.
The dab spacing is the greater of one canvas unit or 3/8 of the stored radius.
Overlapping dabs contribute peak coverage. Canvases without bitmap strokes
continue to use their existing format up to version 14.

Version 16 appends a `float32` spacing percentage to each `BTP1` reference.
The percentage measures the distance between dab centers relative to the
full-pressure brush diameter, from 1% through 200%. Version 15 reads as
18.75%. Bitmap strokes can also use the existing per-sample tilt records
in version 16. Tilt interpolates over a full turn because bitmap tips can
be asymmetric.

Version 17 appends an `int64` drawing scale in canvas units per screen pixel
at pen-down. At 1% the renderer targets approximately one pixel at this scale
and blends back to diameter-based spacing by 3%. It raises the interval for
tips wider than roughly 4,096 pixels at the drawing scale to bound dab sampling.
Versions 15 and 16 use the saved view scale as the drawing scale because the
original stroke zoom was never recorded.


## MLTA framework draft, version 2

Milton saves MLT by default. **File → Export experimental MLTA copy** writes
a separate framework document without changing the current file, undo history
or autosave destination. Bitmap tips, merged groups and multiple active
effects on one layer prevent export. Rendered results can differ for soft
tips, translucent strokes, bristle overlap and blur. Use MLT for the original.

The framework writes version 2 and reads versions 1 and 2. To view a copy,
run `minimal_canvas opengl drawing.mlta` or `minimal_canvas vulkan drawing.mlta`.
The main application's Open command still reads MLT.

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
