# Screen reader and keyboard accessibility: phase 1, quick wins first

## Context

Audionaut cannot be used with a screen reader.
[#196](https://github.com/kvoltmer/Audionaut/issues/196) tracks making it work, NVDA on
Windows 11 first. This document is the plan for the first of the three phases named there.
Slices 0 and 1 are built on the branch `feature/accessibility-quick-wins`
([#325](https://github.com/kvoltmer/Audionaut/pull/325)). On 2026-12-18 the rest was cut down
to the minimum that a screen-reader user would notice: two more slices instead of four. What
was decided against and what is postponed is listed at the end.

What the survey of the code found, before slice 0:

- No control has an accessible title. Sliders, combo boxes and text editors read as
  nothing; buttons read "S", "M", "I", "Disc". Every list and table row reads "Row N".
- Keyboard focus starts on the main window and Tab cannot leave it. There is no
  visible focus indicator.
- Transport state and position are polled by timers; nothing is announced.
- A value change that does not come from a mouse drag (keyboard, screen reader)
  skips the undo step on faders and pans, is ignored by send knobs, and makes the
  header position sliders jump.
- Plain Left/Right are bound to Page Left/Right and would steal arrows from
  focused controls.
- JUCE's Windows announcement speaks through the Windows speech voice, not NVDA.
- JUCE has no Linux accessibility backend. #196 says it has; that text is wrong.

Decisions taken so far (2026-12-08), open to discussion:

- **Phase 1 only** for now, as four small PRs: a slice of quick wins first, then three more. Phases 2 and 3 are
  outlined at the end and not built now.
- Announcements: **no JUCE patch.** Use JUCE's `postAnnouncement` as it is (on
  Windows it speaks in the Windows voice, not NVDA's). Every announcement goes
  through one Audionaut function, so the mechanism can be swapped in one place.
  Whether that second voice is good enough is judged in the NVDA test.
- Arrows **go to the focused control**; paging stays on Left/Right only when
  nothing focused uses them (Alt+Left / Alt+Right as a second key is postponed).
- Each slice is **checked with NVDA on Windows** by the maintainer, from the portable zip
  ([#312](https://github.com/kvoltmer/Audionaut/pull/312)), before a test build is posted
  to #196.

Rules for all slices: new user-facing strings go through `TRANS()`; nothing changes for mouse
users unless a slice says so.

## Feedback from #196 (2026-12-08) and what it changes

The portable 1.8.1 was tried with NVDA; a second tester uses JAWS. One of the comments is
AI-generated, as its author says, and partly wrong (it claims no command has a shortcut;
about 35 do), so its points are taken where the code confirms them.

- **The menu bar cannot be reached by keyboard on Windows**: Alt does nothing. Confirmed in
  the code: the menu bar never takes focus and no key opens it. → slice 0.
- **Shortcuts should be changeable by the user.** → its own issue,
  [#314](https://github.com/kvoltmer/Audionaut/issues/314), independent of this plan;
  default keys for every command are postponed.
- **A second voice for announcements is called a real problem** (in the AI-generated text
  only, not yet confirmed by a tester). → the decision to use JUCE as it is stays for now,
  but this is the first open question.
- **Undo and redo should not be announced; record, play, stop and loop should.** → slice 3.
- **F6 should say the name of the area it lands in.** → slice 2: panels get titles.
- **Narrator and JAWS** as further screen readers to test with. → verification.
- **Two menus, two keys** (2026-12-10): Alt or F10 opens the main menu; Shift+F10 or the
  Application key opens the context menu of what has the focus. Confirmed in the code: every
  context menu opens from a right-click only (about fifteen places test
  `e.mods.isPopupMenu()` in a mouse handler), so none can be reached by keyboard. → postponed;
  F10 alone stays the menu bar (slice 0).
- Ctrl+O "only asks to save the changes": that prompt appears only with unsaved changes, and
  the system's file dialog follows once it is answered. Probably not a bug; to be asked.

Paths below are under `Audionaut/Source/` unless they start with another folder.

## Slice 0: quick wins

Small changes with no design questions, each a few lines, that make the app usable to some
degree before the larger slices. One PR.

1. **Menu bar by keyboard (Windows, Linux).** A new command `focusMenuBar` on F10, and a tap
   of Alt alone, in `Application/AudiumMainWindow.cpp`: it opens the first menu of the
   window's `juce::MenuBarComponent` (`showMenu(0)`). Left/Right then switch menus, Up/Down
   move inside one, and JUCE's menu items are already readable by screen readers. This alone
   gives a keyboard user every command in the app.
2. **Row names**: the `getNameForRow` overrides described in slice 1, item 2.
3. **Titles on standard widgets**: the `setTitle` calls described in slice 1, item 1,
   including "Solo", "Mute", "Input monitor" and "Fold" for the buttons that read "S", "M",
   "I" and "Disc" today.
4. **Recording from the keyboard.** Space starts an armed recording as the Play button does
   (one function both use), and a `toggleRecordArm` command with a default key
   arms the selected track's channels.
5. **Manual**: the four shortcuts the code has and `docs/manual/10-shortcuts.md` lacks (Loop
   Selection, Stretch Clip, Mixer, Right Panel).
6. Remove the placeholder text "RegionComponent" painted behind the region table
   (`RightPanel/RegionComponent.h:61-64`).

Not a quick win, although it looks like one: letting Tab leave the window. It changes who
holds keyboard focus and is only usable with the focus outline of slice 2. The context menu
by keyboard belongs to the focused control and is postponed.

Tests: the title sweep and the row-name tests described in slice 1; a test that
`focusMenuBar` is registered with F10 on builds that have the JUCE menu bar.

## Slice 1: names for every control and row

Goal: NVDA and VoiceOver can read the whole non-arrangement UI. No behaviour change
for mouse users.

Items 1, 2 and 4 are built in slice 0; they are described here. What remains for this slice
is item 3.

1. **Titles on standard widgets** with `setTitle(TRANS(...))`. Do not rename
   components: the header and Assemble slider names carry font sizes that
   `AudiumLookAndFeel::createSliderTextBox` parses.
   - `Interface/Components/HeaderPanel/HeaderComponent.cpp`: tempo, bars, beats,
     sixteenths sliders; Link button keeps its text.
   - `ChannelView/ChannelComponent.cpp`, `MixerPanel/MixerStripElements.cpp`,
     `MixerPanel/MixerBusStripComponent.cpp`: "Solo", "Mute", "Input monitor",
     "Record enable", "Pan", "Volume", each with the track and channel in the
     title ("Solo, Drums channel 1"). Refresh the title where the track name or
     row number is assigned, and call `notifyAccessibilityEvent(titleChanged)`.
   - `ChannelView/ChannelGroupHeaderComponent.h`: `DiscButton`s take their
     existing tooltip as title ("Fold", "Size / Analysis").
   - `MixerPanel/SendKnobComponent.h`: inner knob titled "Send to <aux>".
   - `MixerPanel/EffectEditorComponent.cpp`: dial and key titled with
     `cell->name`, which is only painted today.
   - Dialogs: Assemble sliders and crossfade button, Import placement box, the
     two thread-count boxes, Export combo boxes (an attached Label does not
     title its owner in JUCE), New Region / New Audio Track text editors, Load
     Simulator sliders.
2. **Row names** by overriding `getNameForRow`:
   - `Models/ChannelGroupListBoxModel`, `ChannelSubGroupListBoxModel`,
     `AudioTrackListBoxModel`, `PlayListItemListBoxModel`: track name, "channel N".
   - Table rows are named by the table, not the model: override `getNameForRow`
     in `RegionTableListBox` and `PlayListTableListBox` (region name, start,
     length; clip name or "gap", position) and in a small `TableListBox`
     subclass for `Dialogs/PluginManagerComponent` (name, format, status).
3. **Painted controls get a handler.** One new file
   `Interface/Accessibility/AccessibleControls.h/.cpp` with small reusable
   `juce::AccessibilityHandler` subclasses:
   - a press-button handler (title callback + press action) for
     `StripIo::RouteButton`, `StripName`, `MixerTrackGroupComponent::Band`,
     `PlayListComponent::Header`, the insert slot rows (`InsertSlotListComponent`:
     press = open editor; title says the effect name and "bypassed"), and the
     colour swatches (`PaletteMenuItem`);
   - a read-only value handler (role `progressBar` for `LoadMeter`; `LevelMeter`
     and `StereoMeter` are set `setAccessible(false)`, a 60 Hz level is noise);
   - `StripLevelReadout` gets the title "Volume" so "-6.0" has a meaning;
   - `PlayListTableListBoxItem` reports the clip name it paints.
   Decorative components (`RectangleMarker`, `PositionMarker`, `GridView`,
   `ChannelsHeaderComponent`, `StemBandComponent`) are set not accessible.
4. Remove the placeholder text "RegionComponent" painted behind the region table
   (`RightPanel/RegionComponent.h:61-64`).

Tests (`Audionaut/Catch2Tests/Tests/AccessibilityTests.cpp`, tag `[interface][accessibility]`):
build components as `ExportAudioComponentTests.cpp` does (with `TestEngine`), call
the public `createAccessibilityHandler()` directly (it works without a native
window) and assert title, role, value string and actions; assert `getNameForRow`
on each model. A sweep test walks `HeaderComponent` and a mixer strip and fails on
any accessible Slider, ComboBox, TextEditor or Button with an empty title.

## Slice 2: reach the controls with the keyboard

Goal: every control that matters is reachable with Tab / Shift+Tab, the user can see where
the focus is, and arrow keys change a focused slider.

- **Entry point.** `Interface/Components/MainComponent` becomes a
  `keyboardFocusContainer`, and `AudiumMainWindow` hands focus to it on
  activation, so Tab leaves the window. Shortcuts keep working because the key
  mapping listener sits on the window, above every focused child.
- **Order and F6.** Panels are keyboard focus containers in the order header, channel
  column, arrangement track list, mixer, right panel, set with
  `setExplicitFocusOrder` on the five panels only; inside a panel the JUCE
  default (top to bottom, left to right) is right. F6 / Shift+F6 jump between
  panels (new commands `focusNextPanel`, `focusPreviousPanel`). Each panel is a titled
  group ("Transport", "Tracks", "Arrangement", "Mixer", "Playlists and regions"), so the
  screen reader says where F6 has landed. Without F6 a user has to Tab through every mixer
  strip to get anywhere.
- **Sliders** get `setWantsKeyboardFocus(true)` (JUCE sliders do not take focus
  by default); arrows and Page Up/Down then change the value. A value changed by key is
  **not an undo step** on faders, pans and clip gain - decided on 2026-12-18, see
  "Decided against". JUCE already brackets the mouse wheel, a typed value and a screen
  reader's "set value" as a drag, so those are undo steps as before.
- **Header position by key.** The bars/beats/sixteenths sliders compute the move from
  `lastValue`, which was only set on drag start; it now follows the shown position, so a key
  step moves the play position by exactly one unit. Built:
  [#329](https://github.com/kvoltmer/Audionaut/pull/329), with its test.
- **Send knobs stay out of the Tab order.** They ignore a change that is not a drag, and a
  send can be set with the CLI's `set-send` and the MCP tool `set_send`.
- **Focus outline.** `AudiumLookAndFeel::createFocusOutlineForComponent` draws a
  2 px outline in the accent colour; `setHasFocusOutline(true)` on focusable
  controls. Shown only after keyboard use, so mouse users see no change (track
  the last input type in `MainComponent`).
- **Plain Left/Right** stay bound to `pageLeft` / `pageRight`; they only reach the command
  when the focused control returns false from `keyPressed`, which sliders, lists and text
  fields do not.

Tests: headless focus-order tests in the pattern of JUCE's own traverser tests
(`createKeyboardFocusTraverser()->getAllComponents`), asserting panel order and
that every slider and button of a strip is in it and no send knob is; the header position
test of #329.

To watch when this is tried: `MiddlePanelComponent::createComponents()` and
`PlayListContainerComponent::createComponents()` destroy and recreate their children. If an
edit throws the focus back to the window each time, restoring the focus after a rebuild
(under "Postponed") comes back into this slice.

## Slice 3: hear what the transport does

Goal: the screen reader says what the transport does, and the position on request.
Playback can be heard; whether a recording has started, or the track is only armed, cannot.

- **`Interface/Accessibility/TransportAnnouncer`**, owned by `MainComponent`:
  compares `PlayListScheduler::isPlaying / isRecording / isRecordingArmed` and
  `getTransportLoop()->isLoopActive()` from the existing 60 Hz header timer and
  posts "Playing", "Stopped", "Recording", "Record armed", "Loop on/off" on a
  change only, with `juce::AccessibilityHandler::postAnnouncement`. Undo and redo are not
  announced: the user pressed the key and knows. The text goes through one function that
  takes a replaceable sink, which the tests use.
- **Position on request.** One formatter in `Engine/Provider/TempoProvider`:
  `positionToSpokenString(clocks)` → "1 minute 23 seconds, bar 12 beat 3"
  (hours when needed), and one command `announcePosition` that speaks it (proposed key:
  Ctrl/Cmd+I). `ZoomHandler::secondsToFormattedString` keeps its ruler format.
- **Manual.** A section "Using Audionaut with a screen reader" in
  `docs/manual/10-shortcuts.md`: Tab, F6, arrows on sliders, Alt or F10 for the menu bar,
  what is announced, the position command.

Not a replacement: the MCP server. Its tools edit and read the project; none reports the
transport, and an answer on request, from an agent that has to be running, is not the
confirmation a user needs at the moment a recording starts.

Tests: formatter cases; `TransportAnnouncer` against a recording sink instead of
`postAnnouncement` (state change → one message, no repeats while polling).

## Verification

Per slice:

1. `cmake -B build -S Audionaut/Catch2Tests && cmake --build build`, then
   `./build/AudionautTests_artefacts/AudionautTests "[accessibility]"` and the
   full suite.
2. Build the app (Projucer resave when files were added) and check with
   **VoiceOver** on macOS: Cmd+F5, then walk header → channel column → mixer →
   right panel with Tab and VO keys; read each control's name and value.
3. On Windows, checked with **NVDA**: names (slices 0 and 1), Tab / F6 order, the outline
   and arrows on faders (2), spoken transport (3) - here also judge the separate Windows
   voice that speaks the announcements, and decide whether it is good enough.
4. Narrator, which is built into Windows, as a second check next to NVDA. JAWS is covered
   by a tester on #196.
5. A test build is posted to #196 after slice 0, and again after slice 3.

Regression watch for mouse users: no visible change in slices 1 and 3; slice 2
adds the outline only after keyboard use, and Left/Right paging must still work
with focus on the window.

## Open questions

- Is the separate Windows voice acceptable for announcements, or must they come from the
  screen reader itself? The feedback so far says it is a problem; a tester's own answer is
  still wanted. The ways to do the latter are under "Postponed".
- Is F6 / Shift+F6 the right way to jump between panels for screen-reader users?
- Is Ctrl/Cmd+I for the position free of clashes with NVDA's own commands?
- How often does an edit take the focus away (see slice 2)?

## Decided against (2026-12-18)

- **An undo step for a slider's value changed by arrow key.** Built once as a helper that
  closed the step after a pause; it needed a registry of open edits that undo, redo and the
  strip buttons had to know about. Too much machinery for what it gives: such a change is
  not an undo step.
- **The send knob by keyboard.** A send is set through the CLI or MCP instead.
- **Per-row heights in `Widgets/audium_ListBox.cpp`** for selecting, scrolling and Page
  Up/Down. Built and taken out again: it did not work in the app. To be looked at again only
  if arrow keys in the track list prove unusable with the list as it is.

## Postponed

Left out of phase 1 to keep it small. Each comes back when a tester's report asks for it.

- **Context menu by keyboard** (Shift+F10, the Application key): the largest single item.
  Every context menu opens from a right-click only, in about fifteen components; each would
  implement a small `ContextMenuOwner` interface so that mouse and keyboard show the same
  menu, opened at the control. Until then some actions of track bands, insert slots and
  playlist rows are mouse-only; which of them the menu bar also offers is not yet listed.
- **Focus restored after a rebuild**: record what was focused as (panel, track index,
  channel index, control id) before `createComponents()`, focus the matching new control
  after it.
- **Announcements in the screen reader's own voice**, if the Windows voice is not good
  enough. Two ways without a JUCE patch, both behind the one announcement function:
  the *NVDA Controller Client* DLL from NV Access (LGPL 2.1, NVDA only), or *UIA
  notification events* (`UiaRaiseNotificationEvent`, Windows 10 1709 and later) raised on a
  small provider of our own.
- **More commands**: `announceSelection`, `toggleLoop`, `returnToStart`,
  `movePositionBackward` / `movePositionForward`.
- **A default key for every command**, and the test that fails when one has none. Letting
  the user change shortcuts is [#314](https://github.com/kvoltmer/Audionaut/issues/314).
- Alt+Left / Alt+Right for paging; a handler for `deselectAll`, which is in the Edit menu
  with no target.
- An update to the text of #196: corrected "Current state" (no Linux backend in JUCE) and
  what the test build covers.

## Not in phase 1

- **Phase 2, the arrangement by keyboard.** Edit cursor = the scheduler's start
  position (already exists). A `FocusedClip` value next to
  `Engine/Selection/ClipOverlayTarget` that engine-selects the clip, so Delete,
  Duplicate, Stretch and Auto Edit work unchanged. The move/trim commit logic
  moves out of `Interface/Controls/DraggerControl` into an engine helper that
  mouse and keyboard share; fades via `ClipDynamics` between
  `PlayListItem::onDragStart/onDragEnd` (with a proper undo name; fade handles
  log "Set Clip Gain" today). Range selection, region navigation as named
  markers, split of the current clip only.
- **Phase 3, the corpus workflow.** Region per sentence, export every region to
  its own numbered file (no such feature exists; `PlayListItemExport` is the
  base), time range in the export dialog.
- macOS effect windows (`FloatingPanel_mac.mm`, native `NSPanel`) and hosted
  plugin editors, which JUCE accessibility cannot see into.
- Linux / Orca: needs an AT-SPI backend JUCE does not have.
