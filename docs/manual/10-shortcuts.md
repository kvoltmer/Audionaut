# Keyboard shortcuts

**Cmd** means the Command key on macOS and **Ctrl** on Windows/Linux.
Shortcuts marked *Ctrl* use the Control key on every platform.

## Transport

| Action | Shortcut |
|---|---|
| Play / Stop | Space |
| Record (arm the transport) | R |
| Record-Enable Selected Tracks | Shift+R |
| Say Position | Cmd+I |
| Loop Selection | Cmd+L |

With recording armed, **Space** starts the take as the Play button does.

## File

| Action | Shortcut |
|---|---|
| New Project… | Cmd+N |
| Open… | Cmd+O |
| Save | Cmd+S |
| Save as… | Cmd+Shift+S |
| Export Audio… | Cmd+Alt+B |
| Settings… | Cmd+, |

## Edit

| Action | Shortcut |
|---|---|
| Undo | Cmd+Z |
| Redo | Cmd+Shift+Z |
| Cut / Copy / Paste | Cmd+X / Cmd+C / Cmd+V |
| Select All | Cmd+A |
| Delete | Delete |
| Split | Cmd+E |
| Duplicate | Cmd+D |
| Stretch Clip | Cmd+T |
| Auto Edit: Create Segments… | Cmd+1 |
| Auto Edit: Assemble Sequential… | Cmd+2 |
| Auto Edit: Assemble Random… | Cmd+3 |

## Create

| Action | Shortcut |
|---|---|
| Create Audio Track… | Cmd+Shift+N |
| Create Region… | Cmd+R |

## Options

| Action | Shortcut |
|---|---|
| Follow Transport | Ctrl+F |
| Snap to Grid | Cmd+G |

## View

| Action | Shortcut |
|---|---|
| Full Screen | Cmd+Ctrl+F |
| Mixer | Cmd+Shift+M |
| Right Panel | Cmd+Shift+P |
| Open File Browser | Shift+NumPad 5 |
| Zoom In / Zoom Out | Cmd++ / Cmd+- |
| Page Left / Page Right | ← / → |

## Menu bar

On Windows and Linux, **F10** or a tap of **Alt** opens the menu bar. The
arrow keys move between the menus and their items, **Return** picks one and
**Esc** closes the menu. Every command of the app is in a menu, so this is
the way to all of them without a mouse. On macOS the menu bar is the
system's, with the system's own key for it.

## Controls by keyboard

The window has five panels: the transport in the header, the tracks' column,
the arrangement, the mixer, and the playlists and regions on the right.

| Action | Shortcut |
|---|---|
| Next / previous panel | F6 / Shift+F6 |
| Next / previous control of the panel | Tab / Shift+Tab |
| Change a fader, a pan or a position number | ← ↓ / → ↑ |

An outline marks the control that has the keyboard focus; it shows once
Tab or F6 has been used and goes away with the next mouse click. While a
fader or a list has the focus, the arrow keys are its own, and ← / → do not
page the arrangement. A value changed by arrow key is not an undo step. The
send knobs are not reached with Tab.

## Using Audionaut with a screen reader

Audionaut is tested with NVDA on Windows. The arrangement itself, the clips
on the timeline, is not yet worked by keyboard.

- **Getting around.** F6 goes from panel to panel and the screen reader
  says its name: Transport, Tracks, Arrangement, Mixer, Playlists and
  regions. Tab walks the controls of the panel. Every control says what it
  is and which track, channel or bus it belongs to.
- **Every command** is in the menu bar: F10 or a tap of Alt.
- **The transport is spoken.** "Playing", "Stopped", "Recording", "Record
  armed", "Record disarmed", "Loop on" and "Loop off" are said when they
  happen. So a recording that has started can be told from a transport
  that is only armed.
- **The position on request.** Cmd+I (Transport > Say Position) says the
  play position: the time, then bar and beat, as in "1 minute 23 seconds,
  bar 12 beat 3".
- **Recording.** R arms the transport, Shift+R record-enables the selected
  tracks, and Space then starts the take.

On Windows these announcements are spoken by the Windows voice, not by the
screen reader's own, and only while a screen reader is running.
