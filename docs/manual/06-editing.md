# Editing

All edits are undoable (**Cmd+Z** / **Cmd+Shift+Z**).

## Selecting

Click a clip to select it. Select a **time range** in the arrangement to
address a stretch of material — range selection drives *Create Region* and
range-based splitting. *Edit → Select All* (**Cmd+A**) and *Deselect All*
do what they say.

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
order. You can arrange a track there without touching the timeline: the
row you drop on decides the order, and the clips find their positions
themselves.

Where no clip covers the timeline, the playlist shows an **empty row** -
between two clips, and in front of the first clip if the track does not
start at the beginning. Empty rows come and go as you move clips on the
timeline. Select one and press **Delete** to close the gap: the clips
behind it move left by its length.

### Dropping a region between two rows

Drag a region from the Regions list onto the playlist and drop it between
two rows. The new clip follows the clip in front of it.

- If there is a gap and the region fits into it, nothing else moves.
- If the region is longer than the gap, the clips behind it move right,
  only as far as needed.
- A gap further down takes up the shift: clips move until a gap has room
  for it, and everything behind that gap stays where it is.
- Clips that overlap each other (a crossfade) move together and keep
  their overlap.

Dropped on an empty row, the region goes into that gap, behind the clip
in front of it. Dropped before the first row, the region goes directly in
front of the first clip if there is room, and otherwise takes its start
and pushes it. Dropped after the last row, it follows the last clip.

<figure>
  <img src="img/playlist-drop-region.svg" width="960" alt="Dropping a region between two playlist rows, three cases. One: the region fits into the gap behind the clip in front of it and nothing moves. Two: the region is longer than the gap and the clips behind it move right by the missing amount. Three: the clips behind the region move right until a gap further down takes up the shift, and the clip behind that gap stays.">
  <figcaption>Dropping a region between two rows: it uses a gap where there is one, and the clips behind it make way only as far as needed.</figcaption>
</figure>

### Reordering rows

Drag a row to another place in the playlist to change the order of the
clips. The clip takes its new place and the clips it passes take up the
room it left.

- Moved up the list, the clips it passes move right.
- Moved down the list, the clips it passes move left.
- Clips outside that range do not move, so a gap elsewhere keeps its
  width.

A playlist without gaps stays without gaps, and its length does not
change.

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
