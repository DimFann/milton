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


## MLTA framework draft, version 1

`src/persistence/mlta.h` serializes committed strokes from `mlt::Document`.
Milton continues to load and save MLT. MLTA has no legacy reader.

All numeric fields are little-endian. The eight-byte header is ASCII
`MLTA` followed by the 32-bit version number 1. Each chunk starts with a
four-byte ASCII tag and an unsigned 32-bit payload length in bytes.
There is no padding. Unknown chunks are skipped, and incomplete chunks
invalidate the whole load. An empty document has only a header.

Each `STRK` chunk adds one stroke in drawing order. Its payload is 32 bytes
of metadata followed by 24 bytes for each sample.

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | u32 | Tip, 0 round, 1 rectangle, 2 bristle |
| 4 | i64 | Positive radius in canvas units |
| 12 | u32 | Packed color, most significant byte red, then green, blue, alpha |
| 16 | f32 | Minimum size fraction in [0, 1] |
| 20 | f32 | Aspect ratio in (0, 1] |
| 24 | u32 | Pressure changes size, 0 or 1 |
| 28 | u32 | Nonzero sample count |

Each sample stores two signed 64-bit canvas coordinates, one IEEE 754
binary32 pressure in [0, 1] and a finite binary32 tilt angle in radians.
The decoder accepts up to 1,048,576 strokes and 8,388,608 total samples.
Transient previews, undo history, viewports and GPU state are excluded.
