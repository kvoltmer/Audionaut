# Screen reader and keyboard accessibility: phase 1, quick wins first

## Context

Audionaut cannot be used with a screen reader.
[#196](https://github.com/kvoltmer/Audionaut/issues/196) tracks making it work, NVDA on
Windows 11 first. This document is the plan for the first of the three phases named there.
Slice 0, the quick wins, is built on the branch `feature/accessibility-quick-wins`; the
slices after it are up for discussion before any of their code is written.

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

- **Phase 1 only** for now, as six small PRs: a slice of quick wins first, then five more. Phases 2 and 3 are
  outlined at the end and not built now.
- Announcements: **no JUCE patch.** Use JUCE's `postAnnouncement` as it is (on
  Windows it speaks in the Windows voice, not NVDA's). Every announcement goes
  through one Audionaut function, so the mechanism can be swapped in one place.
  Whether that second voice is good enough is judged in the NVDA test.
- Arrows **go to the focused control**; paging stays on Left/Right only when
  nothing focused uses them, and also gets Alt+Left / Alt+Right.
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
  slice 5 only sets defaults.
- **A second voice for announcements is called a real problem** (in the AI-generated text
  only, not yet confirmed by a tester). → the decision to use JUCE as it is stays for now,
  but this is the first open question.
- **Undo and redo should not be announced; record, play, stop and loop should.** → slice 4.
- **F6 should say the name of the area it lands in.** → slice 3: panels get titles.
- **Narrator and JAWS** as further screen readers to test with. → verification.
- **Two menus, two keys** (2026-12-10): Alt or F10 opens the main menu; Shift+F10 or the
  Application key opens the context menu of what has the focus. Confirmed in the code: every
  context menu opens from a right-click only (about fifteen places test
  `e.mods.isPopupMenu()` in a mouse handler), so none can be reached by keyboard. → slice 3;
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
   (one shared function, see slice 4), and a `toggleRecordArm` command with a default key
   arms the selected track's channels.
5. **Manual**: the four shortcuts the code has and `docs/manual/10-shortcuts.md` lacks (Loop
   Selection, Stretch Clip, Mixer, Right Panel).
6. Remove the placeholder text "RegionComponent" painted behind the region table
   (`RightPanel/RegionComponent.h:61-64`).

Not a quick win, although it looks like one: letting Tab leave the window. It changes who
holds keyboard focus and is only usable with the focus outline and the rebuild handling of
slice 3. The context menu by keyboard waits for the same reason: it belongs to the focused
control, and until slice 3 nothing but the window has the focus.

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

## Slice 2: values that change without a mouse drag

Goal: arrow keys and screen-reader "set value" do the same as a drag, with one undo
step. This is a correctness fix that slice 3 depends on.

- Add an `Interface/Controls/UndoableSliderEdit` helper: it wraps a slider's
  `onValueChange` so that a change arriving outside `onDragStart`/`onDragEnd`
  opens and closes the same undo bracket itself (coalescing repeats within a
  short pause into one step). Apply it to `StripFader`, `StripPan`,
  `MixerBusStripComponent` pan and fader, clip gain `SliderControl`, and the
  effect dials.
- `SendKnobComponent.h:197-205`: `dragged()` must accept a non-drag change.
- `HeaderComponent.cpp:163-202`: the bars/beats/sixteenths sliders compute the
  move from `lastValue`, which is only set on drag start; set it on every
  change so a keyboard step moves the position by exactly one unit.
- `Widgets/audium_ListBox.cpp`: `selectRow`, `scrollToEnsureRowIsOnscreen` and
  Page Up/Down assume one fixed row height; use the per-row heights the fork
  already sums in `getAllRowsHeight`.

Tests: drive each slider with `setValue(..., sendNotificationSync)` and assert the
engine value and exactly one undo step; list box test with mixed row heights.

## Slice 3: Tab order, visible focus, arrow keys

Goal: every control is reachable with Tab / Shift+Tab and the user can see where
focus is.

- **Entry point.** `Interface/Components/MainComponent` becomes a
  `keyboardFocusContainer`, and `AudiumMainWindow` hands focus to it on
  activation, so Tab leaves the window. Shortcuts keep working because the key
  mapping listener sits on the window, above every focused child.
- **Order.** Panels are keyboard focus containers in the order header, channel
  column, arrangement track list, mixer, right panel, set with
  `setExplicitFocusOrder` on the five panels only; inside a panel the JUCE
  default (top to bottom, left to right) is right. F6 / Shift+F6 jump between
  panels (new commands `focusNextPanel`, `focusPreviousPanel`). Each panel is a titled
  group ("Transport", "Tracks", "Arrangement", "Mixer", "Playlists and regions"), so the
  screen reader says where F6 has landed.
- **Sliders** get `setWantsKeyboardFocus(true)` (JUCE sliders do not take focus
  by default); arrows and Page Up/Down then change the value through slice 2.
- **Focus outline.** `AudiumLookAndFeel::createFocusOutlineForComponent` draws a
  2 px outline in the accent colour; `setHasFocusOutline(true)` on focusable
  controls. Shown only after keyboard use, so mouse users see no change (track
  the last input type in `MainComponent`).
- **Arrow keys.** In `AudiumMainWindow::makeCommands()` add Alt+Left / Alt+Right
  to `pageLeft` / `pageRight`. Plain Left/Right stay as a second key; they only
  reach the command when the focused control returns false from `keyPressed`,
  which sliders, lists and text fields do not.
- **Focus survives rebuilds.** `MiddlePanelComponent::createComponents()` and
  `PlayListContainerComponent::createComponents()` destroy and recreate their
  children. Before a rebuild record what was focused as (panel, track index,
  channel index, control id); after it, focus the matching new control.
- **Context menu by keyboard.** A new command `showContextMenu` on Shift+F10, and on the
  Application key on Windows and Linux, opens the menu a right-click would open on the
  focused control. It is a different menu from the menu bar of slice 0 and has its own key;
  F10 alone stays the menu bar.
  - A small interface `Interface/Accessibility/ContextMenuOwner` with one method that builds
    and shows the component's menu. Every component that opens a menu from a right-click
    implements it and calls it from its mouse handler too, so mouse and keyboard show the
    same menu: channel strip and track header (`ChannelComponent`, `AudioTrackBaseComponent`),
    mixer strips, bus strips and track bands, send knobs, insert slots, playlist rows and
    headers, clips, the region table, and the plugin manager rows.
  - The command walks from the focused component up its parents to the first owner and asks
    it for the menu; with none it does nothing. In a list or table the menu is the one of the
    selected row.
  - The menu opens at the control, not at the mouse position
    (`PopupMenu::Options().withTargetComponent`), with its first item highlighted. Arrows,
    Enter and Escape then work as in the menu bar, and Escape gives the focus back to the
    control.
  - The handlers of slice 1 report the `showMenu` action for these controls, so a screen
    reader can offer the menu itself.
  - To be checked first: whether JUCE passes the Application key on to the app as a key
    press on Windows. If it does not, Shift+F10 is the only key, without a JUCE patch.
- `StandardApplicationCommandIDs::deselectAll` is in the Edit menu but no target
  registers it; register it in `AudiumMainWindow` (Escape) or remove the item.

Tests: headless focus-order tests in the pattern of JUCE's own traverser tests
(`createKeyboardFocusTraverser()->getAllComponents`), asserting panel order and
that every slider and button of a strip is in it; a rebuild test for focus restore; a test
that `showContextMenu` reaches the owner of the focused control and its parents' owner when
the control has none, and that a right-click and the command build the same items.

## Slice 4: spoken transport and position

Goal: the screen reader says what the transport does, and the position on request.

- **One announcement function.** `Interface/Accessibility/Announcer.h`:
  `announce(text, priority)` is the only caller of
  `juce::AccessibilityHandler::postAnnouncement`, and takes a replaceable sink
  (used by the tests, and the one place to change if the Windows voice turns
  out to be unacceptable). `Submodules/JUCE` is not touched.
- **Fallback if the Windows voice is not good enough** (not built unless the NVDA
  test says so; both sit behind `announce` and need no JUCE patch as far as checked):
  1. *NVDA Controller Client*, a small DLL from NV Access (LGPL 2.1, loaded at
     run time, shipped next to the Windows build):
     `nvdaController_testIfRunning`, `nvdaController_speakText`,
     `nvdaController_cancelSpeech`, `nvdaController_brailleMessage`. The text is
     spoken by NVDA's own voice and shown in braille. When NVDA is not running
     `announce` falls back to `postAnnouncement`. NVDA only: nothing changes for
     JAWS or Narrator. Its readme asks callers not to speak while Windows is
     locked or on the secure screen.
  2. *UIA notification events* (`UiaRaiseNotificationEvent`, Windows 10 1709 and
     later), read by the screen reader that is running - Narrator, and NVDA and
     JAWS as far as known, to be confirmed in a test. The one to look at if JAWS
     matters. The event is raised on a UIA provider, and JUCE does not load the
     function, so it is looked up in `UIAutomationCore.dll` at run time. Two
     ways to get a provider, read from the JUCE 9.0.2 source and not yet run on
     Windows:
     - *An own minimal provider (preferred):* a hidden child window of the main
       window that answers `WM_GETOBJECT` with a small
       `IRawElementProviderSimple` of ours; the notifications are raised on it.
       About 100 lines of Windows-only code, no JUCE internals. OSARA, the
       accessibility extension for REAPER, is believed to work this way; its
       source is to be read before building.
     - *JUCE's provider (not recommended):*
       `AccessibilityHandler::getNativeImplementation()` does return a real
       provider, the one JUCE itself raises its events on, but the method is
       marked internal and its class is only forward-declared in the public
       headers. Using it means a `reinterpret_cast` to `IUnknown*` that relies
       on the class layout and breaks without a compile error if JUCE changes it.

  NVDA's own Developer Guide covers add-ons and app modules, which users would have
  to install - not planned.
- **`Interface/Accessibility/TransportAnnouncer`**, owned by `MainComponent`:
  compares `PlayListScheduler::isPlaying / isRecording / isRecordingArmed` and
  `getTransportLoop()->isLoopActive()` from the existing 60 Hz header timer and
  posts "Playing", "Stopped", "Recording", "Record armed", "Loop on/off" on a
  change only. Undo and redo are not announced: the user pressed the key and knows.
- **Position text.** One formatter in `Engine/Provider/TempoProvider`:
  `positionToSpokenString(clocks)` → "1 minute 23 seconds, bar 12 beat 3"
  (hours when needed). `ZoomHandler::secondsToFormattedString` keeps its ruler
  format.
- **New commands** in `AudiumCommandIDs.h` + `makeCommands()`:
  `announcePosition`, `announceSelection` (range start, end, length),
  `toggleRecordArm`, `toggleLoop`, `returnToStart`, and
  `movePositionBackward` / `movePositionForward` (one grid step from
  `SnapToGridHandler::getGridInSegments`, via
  `PlayListScheduler::setAbsoluteStartPosition`), which speak the new position.
- **Space starts an armed recording** (built in slice 0). `playStop` calls only
  `startPlaying()` while the Play button also records when armed
  (`HeaderComponent.cpp:74-83`); that logic moves into one function both use.

Tests: formatter cases; `TransportAnnouncer` against a recording sink instead of
`postAnnouncement` (state change → one message, no repeats while polling);
command tests for position stepping.

## Slice 5: shortcuts and the manual

- Give every command a default key in `makeCommands()` /
  `AudiumApplication::getCommandInfo`: the six commands that have none
  (Cleanup Regions, Separate Stems, Create Aux Bus, Aux Buses, Plugin Manager,
  Revert) and the new ones from slices 3 and 4. Proposed keys for the new ones:
  position Ctrl/Cmd+Shift+P is taken, so `announcePosition` = Ctrl/Cmd+I,
  `announceSelection` = Ctrl/Cmd+Shift+I is taken by Import → Ctrl/Cmd+Alt+I,
  `toggleRecordArm` = R, `toggleLoop` = L, `returnToStart` = Home,
  position step = , and . - all of these are proposals. Ctrl/Cmd+R and Ctrl/Cmd+L are
  taken (Create Region, Loop Selection). Letting the user change shortcuts is #314 and not
  part of this slice.
- `docs/manual/10-shortcuts.md`: add the four shortcuts the code has and the
  manual lacks (Loop Selection, Stretch Clip, Mixer, Right Panel), the new
  ones, and a section "Using Audionaut with a screen reader" (Tab, F6, arrows
  on sliders, F10 for the menu bar and Shift+F10 for the context menu, the announce
  commands). Fix `docs/manual/05-concepts.md`, which
  still says trimming retrims every clip using the region.
- A test that fails when a command in `getAllCommands` has neither a default
  key nor an entry in an explicit "no key" list.
- An update to the text of #196: corrected "Current state" (no
  Linux backend in JUCE) and what the test build covers.

## Verification

Per slice:

1. `cmake -B build -S Audionaut/Catch2Tests && cmake --build build`, then
   `./build/AudionautTests_artefacts/AudionautTests "[accessibility]"` and the
   full suite.
2. Build the app (Projucer resave when files were added) and check with
   **VoiceOver** on macOS: Cmd+F5, then walk header → channel column → mixer →
   right panel with Tab and VO keys; read each control's name and value.
   Accessibility Inspector (Xcode tools) for names without a title.
3. Windows portable zip from a manual `release-windows.yml` run on the slice branch
   (#312), checked with **NVDA**: names (slice 1), arrows on
   faders and one undo step each (2), Tab/F6 order and outline, and Shift+F10 on a strip, a
  playlist row and a clip with every item of the menu read (3), spoken
   transport (4) - here also judge the separate Windows voice that speaks the
   announcements, and decide whether it is good enough.
4. Narrator, which is built into Windows, as a second check next to NVDA. JAWS is covered
   by a tester on #196.
5. A test build is posted to #196 after slice 0, and again after slice 4.

Regression watch for mouse users: no visible change in slices 1, 2, 4; slice 3
adds the outline only after keyboard use, and Left/Right paging must still work
with focus on the window.

## Open questions

- Is the separate Windows voice acceptable for announcements, or must they come from the
  screen reader itself? The feedback so far says it is a problem; a tester's own answer is
  still wanted. The two ways to do the latter without a JUCE patch are listed as the
  fallback in slice 4.
- Are the proposed keys in slice 5 free of clashes with NVDA's own commands?
- Is F6 / Shift+F6 the right way to jump between panels for screen-reader users?
- Should mute, solo and volume changes made by shortcut be announced briefly?
- The right-click menu tried on 2026-12-08 was "not handled very well" by NVDA. Which menu
  was it, and what was read? JUCE's menu items are readable in the menu bar; whether a menu
  opened by right-click behaves differently is checked in the slice 0 test.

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
