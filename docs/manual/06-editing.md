# Editing

All edits are undoable (**Cmd+Z** / **Cmd+Shift+Z**).

## Selecting

Click a clip to select it. Select a **time range** in the arrangement to
address a stretch of material — range selection drives *Create Region* and
range-based splitting. *Edit → Select All* (**Cmd+A**) and *Deselect All*
do what they say.

**Shift-click** in the arrangement sets a range without dragging: with
nothing selected it selects from the start position (where playback begins)
to the click; with a range selected it moves the range's nearer end to the
click, which extends the range from outside and shortens it from inside.
Keep the button down and drag to go on moving that end. With snapping on,
only that end snaps to the grid.

## Splitting

*Edit → Split* (**Cmd+E**):

- With **no range selected**, the clip under the playhead is cut in two at
  the playhead position — on every track that has a clip there.
- With a **range selected**, the clip is cut into up-to-three pieces: before,
  inside, and after the range.

Each piece gets its own freshly named region (numbered after the original),
and fades stay with the edge they belong to.

## Creating and managing regions

- *Create → Create Region…* (**Cmd+R**) names the selected range as a region.
  The clip containing the range is unchanged — the region is added to the
  pool for later use.
- Regions can be renamed in the Regions list.
- *Edit → Delete Unused Regions* clears out every region no clip uses.
- Trimming the edge of a clip whose region other clips also play gives
  that clip its own freshly named copy of the region first, so the other
  clips stay as they are. Undo removes the copy again.

## Moving, duplicating, deleting clips

- **Drag** a clip to move it along the timeline (snap to grid applies when
  enabled).
- **Cmd+D** duplicates the selected clip.
- **Delete** removes the selected clip from the timeline (the region and its
  audio remain).
- Drag a region from the Regions list into the arrangement to place a new
  clip of it.

## Arranging in the playlist

The playlist in the right panel shows a track's clips as rows, in timeline
order. You can arrange a track there without touching the timeline: where
you drop decides the order, and the clips find their positions themselves.

Where no clip covers the timeline, the playlist shows an **empty row** -
between two clips, and in front of the first clip if the track does not
start at the beginning. Empty rows come and go as you move clips on the
timeline. Select one and press **Delete** to close the gap: the clips
behind it move left by its length.

### Dropping a region on the playlist

Drag a region from the Regions list onto the playlist. The rows read as a
sequence of clips and gaps, and the region goes where you drop it:

- **On the line between two rows** - the upper or lower half of a clip
  row - the new clip goes directly in front of or behind that clip. If
  there is an empty row on that side, the gap shrinks by the clip's length
  and nothing else moves.
- **On an empty row**, the new clip takes the gap's place: it starts
  where the gap starts, and the clips behind follow it directly. They move
  left if the region is shorter than the gap, right if it is longer.

Where there is no gap, or the gap is shorter than the region, the clips
behind move right by what is missing. Whatever moves, moves by the same
amount, so the other gaps keep their width. Clips that overlap each other
(a crossfade) keep their overlap. Below the last row, the region follows
the last clip.

<figure>
  <img src="img/playlist-drop-region.svg" width="960" alt="Dropping a region on the playlist, four cases. One: dropped on the line in front of an empty row, the region follows the clip in front of it, the gap shrinks and nothing moves. Two: dropped on the empty row, the region takes the gap's place and the clips behind move left to follow it. Three: dropped on the line behind the empty row, the region ends where the next clip starts, the gap shrinks and nothing moves. Four: dropped where the gap is shorter than the region, the clips behind move right by what the gap lacks, and a gap further down keeps its width.">
  <figcaption>Dropping a region: on a line next to an empty row the gap shrinks, on the empty row itself the region replaces it.</figcaption>
</figure>

### Reordering rows

Drag a row to another place in the playlist to change the order of the
clips. The targets are the same as for a region: the line in front of or
behind a clip row, or an empty row. The clip leaves no gap where it was:
the clips it passes take up the room it left.

- Moved up the list, the clips it passes move right.
- Moved down the list, the clips it passes move left.
- Clips outside that range do not move, so a gap elsewhere keeps its
  width.

A playlist without gaps stays without gaps, and its length does not
change. Dropped on an empty row, the clip takes that gap's place.

<figure>
  <img src="img/playlist-reorder.svg" width="960" alt="Reordering clips within the playlist, three cases. One: a clip moved up the list takes its new place and the clips it passes move right into the room it left. Two: a clip moved down the list goes to its new place and the clips it passes move left to close the room it left. Three: a gap elsewhere in the playlist keeps its width and the clip behind it stays.">
  <figcaption>Reordering rows: only the clips between the old and the new place move.</figcaption>
</figure>

## Clip gain and fades

Every clip carries its own dynamics:

- **Clip gain** — per-channel volume for just that clip, adjusted directly
  on the clip.
- **Fades** — drag the fade handles at a clip's edges to create fade-ins and
  fade-outs. The default curve is equal-power; the curve can be bent. Fade
  ramps may extend *beyond* the clip's edge — the fade then reads
  neighbouring source material, which is how two butting clips crossfade.

![A crossfade at a clip joint: the outgoing clip's fade-out and the incoming clip's fade-in overlap](img/clip-fades.png)

To crossfade two clips that overlap, hold **Shift** while dragging or
trimming one of them: wherever it overlaps a neighbour, the left clip fades
out and the right clip fades in over exactly the overlap, updating live as
you drag. Releasing Shift, or dragging out of the overlap, brings the
original fades back; the crossfade is one undo step.

Crossfades at segment joints can also be created automatically by Auto Edit
(see [Analysis and Auto Edit](08-analysis-and-auto-edit.md)); their default
length and curve are configured in *Settings → Auto Edit*.

## Clip speed

Hold **Cmd+Alt** and drag a clip's edge to change its speed, tape-style:
the audio plays faster or slower — by default pitch and length change
together (re-pitch), so half-length is double speed and one octave up. The
clip shows its ratio (*×2.00*) next to its name, and the analysis markers,
fades and waveform follow the stretch. Speeds range from ×0.25 to ×4; a
plain edge drag still trims. A clip routed at a speed other than ×1 keeps
its region untouched — splitting, cloning and exporting all preserve the
speed and mode, and one undo reverts a stretch. While the *Stretch Clip*
panel (*Edit → Stretch Clip…*, **Cmd+T**) is open on a clip, that clip is in stretch
mode: its edges stretch on a plain drag, no modifiers needed. The check
mark and the panel's close chip keep the session as one undo step;
Escape reverts everything since the panel opened.

The panel's **Mode** box picks how the speed is realised. *Re-Pitch* (the
default) is classic varispeed. *Time-Stretch* keeps the clip's pitch while
the length changes — a pitch-preserving time-stretch, powered by the
[Rubber Band Library](https://breakfastquay.com/rubberband/) R3 engine. The
switch applies live and also plays out in exports and bounces; extreme
ratios smear sharp transients, which is the nature of the technique.

## Separate Stems

*Edit → Separate Stems…* splits the selected clip into Drums, Bass, Other
and Vocals tracks using a source-separation model that runs on your machine.
See [Stem separation](13-stem-separation.md).

## Per-clip context menu

Right-click a clip for **Export…** — bounce just that clip to a WAV, FLAC, AIFF, Ogg
Vorbis or MP3 file (see [Exporting audio](09-export.md)).

## Snap and zoom

The grid snaps drags to musical positions (*Options → Snap to Grid*, **Cmd+G**,
turns snapping off to place freely); *View → Zoom In / Zoom Out*
(**Cmd++** / **Cmd+-**) and paging (**←** / **→**) navigate, and *Follow
Transport* keeps the playhead in view.
