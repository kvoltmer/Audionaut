# The main window

![The main window: header bar, channel strips, arrangement and the right panel](img/main-window.png)

The window has three areas: the **header bar** across the top, the **middle
area** with channel strips and the arrangement timeline, and the **right
panel** with regions and playlists. The **mixer** opens along the bottom of
the middle area ([The mixer, effects and plugins](14-mixer-and-effects.md)).
A separate floating **File Browser** window is available from the *View* menu.

## Header bar

The header carries everything global:

- **Link** — enables Ableton Link, syncing tempo and transport with other
  Link-enabled software on your network.
- **Tempo** — the project tempo in BPM. All bar/beat positions derive from it.
- **Position** — the transport position in bars, beats and ticks; editable.
- **Play / Stop / Record / Loop** — the transport. **Space** toggles
  play/stop. Record arms the transport for recording (see
  [Recording](07-recording.md)).
- **Master meter and volume** — a stereo level meter and the master output
  gain.
- A button to show or hide the right panel.

## Channel strips

Each track shows its channels as strips on the left of the arrangement. Per
channel:

- **M** — mute, **S** — solo
- **Record** — arms the channel for recording
- **Monitor** — routes the channel's input to the output while armed
- a level meter, gain and pan controls
- a small **menu button** in the top-left corner with two submenus:
  **Waveform Size** and **Routing** (see [Audio routing](#audio-routing))

Channel height is adjustable (micro / small / medium / large / huge) to fit
many channels on screen — set it per channel with **Waveform Size** in the
strip menu, or for the whole track by **right-clicking the track header** and
choosing a size from the **Waveform Size** submenu. The same track-header
menu also holds the **Show Analysis** toggles (see
[Analysis and Auto Edit](08-analysis-and-auto-edit.md)).

Right-clicking a channel offers **Copy selected channel(s) to new track**.

### Moving channels

Drag a channel strip to give it another place:

- **Within its track** — drop it between two channels to change the order.
- **Onto another track** — the channel moves there, in front of the channel
  you drop it on, with its mixer settings, its audio file and its clips.
- **Below the last track** — the channel gets a new track of its own.

Hold **Alt** while dropping onto another track or below the last one to copy
the channel instead of moving it. A selected channel takes the other
selected channels of its track along. Each drop is one undo step.

What happens to the channel's clips depends on the track it arrives on:

- Where that track has clips at the same positions as the channel's clips —
  one for each — the channel becomes a part of them: each of those clips
  simply has one channel more. They keep their own length, fades and speed;
  the channel brings its clip gain.
- Otherwise the channel's clips lie beside the clips the track already has,
  as clips of their own.

So two mono tracks recorded or edited alike become one two-channel track by
dragging the channel of one onto the other.

### Audio routing

The strip menu's **Routing** submenu offers **Input** and **Output**, each
listing the channels of the current audio device (as chosen in *Settings →
Audio*) with the current choice ticked.

- **Input** picks the hardware input that feeds the channel when it is armed
  or monitoring. The default, **Auto**, uses the input with the same number
  as the channel's position in its track — the first channel of a track
  takes input 1, the second input 2, and so on. Under **Tracks**, the menu
  also lists the other tracks of the project: a channel can take another
  track as its input instead, either one of its channels or the **Left** or
  **Right** side of its stereo output (see
  [Recording another track](07-recording.md#recording-another-track)).
- **Output** picks where the channel's signal goes. The default, **Main Bus**, sends
  it through the pan control into the stereo main mix, which passes through
  the master volume and shows on the master meter. Choosing a device output
  instead sends the channel — after its own gain, unpanned — directly to
  that output, bypassing the main mix, master volume and master meter. Use
  this to feed an external mixer or a separate headphone or monitor output.
  **Internal Only** sends it to neither: the channel is then heard only by
  the tracks that take it as their input. Its sends still run.

A channel routed away from the defaults says so under its pan slider
(*In 3*, *Out 4*); the note turns red when the current device cannot
provide the route. A channel that takes another track as its input names
it there (*In: Drums L*). With a direct output the pan slider is disabled — the
signal bypasses the pan and the main bus entirely.

Routing changes are undoable and saved with the project. If you later open
the project with a device that lacks the chosen channel, the menu lists the
saved choice as *not available* and the channel stays silent (or cannot be
armed) until you pick an available channel or switch back to the original
device — the saved routing is kept.

## Arrangement

The timeline. Tracks run horizontally; clips are drawn with their waveforms
and can be dragged, trimmed and split. A bar/beat grid underlies everything
(snapping can be toggled), and analysis results — segment boundaries,
beats — can be displayed over the material.

Navigation: **Cmd++** / **Cmd+-** zoom, **←** / **→** page left and right,
*Options → Follow Transport* (**Ctrl+F**) keeps the view on the playhead.
*Options → Snap to Grid* (**Cmd+G**) switches snapping to the grid on and off.

## Right panel

Two stacked lists, divided by a draggable resizer:

- **Regions** — every named region in the project. This is the pool of
  material you can place on the timeline.
- **Playlists** — the sequence of clips per track, with an empty row for
  every gap between them. See
  [Arranging in the playlist](06-editing.md#arranging-in-the-playlist).

## File Browser

*View → Open File Browser* opens a floating file tree (starting in your
Music folder). Select one or more audio files and drag them into the
arrangement to import them.

## Processing load

Audionaut renders the tracks on several processor cores at once, so a
project with many tracks, time-stretched clips or effects does not hang on
a single core. *Settings → Processing* has one choice, **Processing
threads**: **Default** uses the machine's cores but leaves one for the
interface and for reading from disk; **1** renders everything on the audio
thread, as earlier versions did. A change applies at once. An export
renders on one thread whatever is set here, and sounds the same either way.

*View → Processing Load* opens a small floating window that shows where the
time goes:

- one bar per thread, the audio thread first, each coloured by the tracks
  it rendered a moment ago;
- **Audio Callback** and **Peak**: how much of the time for one block the
  audio thread needed before it handed the block on. This is the figure
  that must stay under 100 % for playback without dropouts;
- **Work of one core**: the work of all threads added up, so 250 % means
  two and a half cores are busy;
- **Voices**, the clips sounding right now, and **Threads**;
- **Overruns**, the blocks that were not ready in time, and **Stalls**, the
  times the audio thread had to wait long for another thread. Both count
  from when the audio device started.

## Help

*Help → Audionaut Manual* opens this manual in your browser. On Windows and
Linux the Help menu also holds *Check for Updates…* and *About*; on macOS
those are in the application menu.
