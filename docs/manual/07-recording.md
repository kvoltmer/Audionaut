# Recording

Audionaut records onto armed channels while the transport plays.

## Setting up

1. Pick your **input device** in *Settings → Audio* and enable the input
   channels you need.
2. Choose which input feeds each channel in the strip menu under
   **Routing → Input**. By default a channel records the input with the same number as its
   position in the track; pick any other input to record, say, a single
   microphone onto several tracks or an interface's input 5 onto a mono
   track (see [Audio routing](04-main-window.md#audio-routing)).
3. **Arm** the channels to record with the **Record** button on each channel
   strip. An armed channel's meter shows the incoming level. A channel whose
   input the current device does not provide cannot be armed. From the
   keyboard, **Shift+R** (**Transport → Record-Enable Selected Tracks**) arms
   every channel of the selected tracks, and disarms them again.
4. Optionally enable **Monitor** on a channel to hear its input through the
   channel's output while armed.

## Recording a take

Arm the transport with the header **Record** button (**R**), then press **Play**
(**Space**) — recording starts at the playhead. Pressing the record button
while already playing also starts recording on the fly. Stop with **Space**.

Each armed channel records to its own audio file inside the project package;
the take appears on the timeline as a new numbered take region. A take is a
single undoable action — **Cmd+Z** removes it entirely.

While a clip is still recording it cannot be moved or trimmed; once
recording stops it behaves like any other clip.

## Recording another track

A channel can record what another track plays instead of a hardware input,
to print a track with its effects or to gather several tracks on one.

1. On the channel that records, open **Routing → Input → Tracks**, pick the
   source track and one of its channels, or **Left** or **Right** for a side
   of its stereo output.
2. Arm the channel and record as usual. No audio device input is needed.

What is recorded is the source track after its insert effects and its
fader. One of its channels is taken before its pan; **Left** and **Right**
are the track's panned channels summed, without those that go to a hardware
output of their own. The effects of the recording track itself are not in
the take: as with a hardware input, they shape what you hear while
monitoring and what the take plays back through afterwards.

The take lands exactly where the source plays on the timeline, whatever
latency the effects add.

- **Mute** on the source silences the take. **Solo** does not, whichever
  track is soloed: you can solo the recording track and still record.
- To keep the source out of the mix while it is recorded, set its output to
  **Internal Only** ([Audio routing](04-main-window.md#audio-routing)).
  Otherwise you hear it twice when the recording channel monitors.
- A track cannot take its input from itself or from a track it feeds, the
  menu greys those out. Removing the source track puts the channel back on
  its hardware input.
- A monitored track input is heard slightly late when effects with latency
  are in use: the source is already compensated when it is taken. The take
  itself is not affected.
- An export does not include monitored track inputs, like it includes no
  hardware input.
