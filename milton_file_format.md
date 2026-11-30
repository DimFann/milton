Milton File (.MLT) format v1
============================

The major number in Milton's version corresponds to the maximum MLT file format
it can read. For instance, Milton x.N.x can read MLT files vN, vN-1, ..., v1.
At the time of this writing there is only Milton v1.x.x and MLT v1.

The files src/persist.(c|h), functions `milton_save` and `milton_load` serve as
documentation for the file format. If this is not enough, please contact me at
bigmonachus@gmail.com

The color history keeps five swatches in the main file body for older readers.
Newer saves append an optional `HST1` footer (four-byte tag, followed by five
RGBA `float32` swatches) for the additional colors.

Stroke flag bit 5 formerly enabled Preserve opacity. It is now reserved and
ignored: old flagged strokes render as ordinary paint. Bit 6 still denotes blur.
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
