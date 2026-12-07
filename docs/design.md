# Live Remote: design and behaviour

How Live Remote behaves on the MPC: the model behind every view, the screen, the input grammar, and what each view,
key and control does. The on-screen Help (the **?** in the status bar) is the reference for the current behaviour
of each view; this document describes the design as a whole.

## 1. Principles
- **A remote, not a second Live.** Live Remote shows and edits the Set that is open in Ableton Live. It never keeps
  a copy of its own: everything shown comes from Live, and every edit is made through Live, as one step in Live's
  undo history.
- **Every task has a touch path and a hardware path.** Neither is the fallback of the other: what a tap or a drag
  does, the wheel, the keys or the Q-Links can do too.
- **Keys do what their printed label says**, or the nearest thing Live has. Where Live has no match, the function
  sits on a key whose meaning is close, and Help names it.
- **State is shown, not explained.** The screen carries no explanations; they live in Help.
- **Deleting is undoable.** Erase and Delete ask first on a confirm sheet (switchable, section 13); every edit can
  be undone with Undo, and the message line names the step.

## 2. The model: one focus, one selection
- **Two panes, one focus.** The upper pane holds the device page and the other "control" views (Devices, Mixer,
  Browser, Track I/O, Tempo, Notes, Q-Links). The lower pane holds the Set: Song, Track level, Clip, Session. Both
  are visible at once. The **focused** pane owns the wheel, the wheel press, - and +, the Q-Links and the action
  row; the other pane is dimmed. A tap on a pane focuses it; a key that opens a view opens it in its pane and focuses
  it.
- **One selection, shared by every view**: a track; on it a clip or a time range; in a clip, notes; on a track, a
  device and in it a parameter bank; in the Session, a scene. Changing the view never changes the selection; a view
  opens on the selection.
- **The MPC's selection is its own.** It is independent of the selection in Live's window, so one person can work on
  the MPC while another works in Live. MPC navigation never moves Live's selected track, scene, detail clip or device,
  and Live's selection never moves the MPC. **Settings > Follow Live** joins the two selected tracks for one person
  using both.
- **Levels, not modes**: Song > Track level > Clip. A wheel press (or a double tap) goes one level down, - goes up.
  The other views are siblings reached by their keys; - returns to where you came from (a real history).
- **Overlays**: Home, Settings, Help, the Bluetooth page and the confirm sheet appear over both panes and close with -.

## 3. The screen
From top to bottom:
- **Status bar**: `<` (back, as -), the view's name (a tap opens Home), the selected track (its colour; a red dot when
  armed in Live; a tap opens the Song), Follow, Stop / Play / Rec, Auto Arm, + (MIDI overdub), Re-Enable, the position
  (bar.beat) and tempo (a tap opens the Tempo page), Loop, the metronome, status chips (REC READY / REC / REC AUTO,
  Live's connection, Bluetooth headphones, Note Repeat rate, Full / Half / 16 Levels, a fixed take length), AUTO
  (the Automation Mode), Undo, Redo, Shift and ?.
- **Follow** (beside Stop) is Live's Follow, one switch with Live's window: gold while on. While Live plays, Track
  level and the zoomed-in Song turn their page with the playhead as Live's window does. A scroll by hand pauses it
  (the button is then outlined); Play, switching Follow on or setting the playhead resumes it.
- **Message line**: on the left what the focused view has open, or what is being carried (shortened in the middle so
  its place stays readable); on the right what just happened (1.5 s). Messages never cover a view or a control.
- **The two panes** with a divider between them.
- **Action row**: the focused view's own actions as buttons, then **Layout**. When they do not fit, `>` shows the
  rest. Nothing lives behind an invisible gesture.
- **Q-Link strip**: four slots for the four Q-Links: parameter name, value, arc, in the colour of what they control,
  and the bank name. A dot on a slot shows the parameter's automation (red: automated, grey: overridden). A slot can be
  dragged: the touch path of every Q-Link.

### Layout
The divider has four places, reached by dragging it (it settles on the nearest) or by the action row's Layout button:
- **Compact**: the device page at Push's proportions (x 4/3: 1280 x 213), the Set below.
- **Large**: the device page taller, for precise touch editing of curves, envelopes and waveforms; each Q-Link bank uses
  the height by what it holds (a bank under the device's graphic keeps its columns, a bank free of it becomes a 2 x 2
  block of large cells).
- **Full**: the focused pane alone (the device page, or the Song / Track / Clip / Session). The upper pane comes back
  with Layout, the divider, a key of an upper view, or - when the history returns to it.

### Shift legend
A double tap on **Shift** (the key or the on-screen button) opens the legend: every Shift function of the panel, a tap
on one does it. Any other input closes it. Holding Shift never opens it.

## 4. Input grammar
One meaning each, in every view:

| Input | Meaning |
|---|---|
| Tap | select |
| Double tap | open (one level down / edit) |
| Drag on an object | move it (release places it); on empty space: scroll or a box selection |
| Drag on an edge or handle | resize / trim |
| Two fingers | pinch: zoom; drag: scroll |
| Long press | the object's actions, as a menu at the finger; never destructive, never the only path |
| Wheel | the focused view's main list (tracks, clips, notes, devices, browser entries) |
| Shift + wheel | fine steps, or the view's second list |
| Wheel press | open the selection, or confirm (place, load) |
| Shift + wheel press | the action row by hardware: the wheel walks, a press fires, - leaves |
| - | back: put a carried object back, close, go up a level; else the previous view |
| + | the view's Add |
| Q-Links | the four parameters of the strip; Shift: fine; touching one is an automation gesture in Live |
| Q-Link key | the next Q-Link bank (Shift: the previous one) |
| A view key held | **peek**: that view over the whole area while held; let go, everything is as it was (a tap switches) |

### Moving and copying: one transaction
- **Start**: Copy (picks up a copy of the selection) or a drag on the object.
- **During**: a ghost shows where it lands, in the clip's colour with a gold frame, red where it would cover another
  clip; the origin is dimmed for a move; the message line names what is carried and where. The wheel moves it by the
  grid (Shift: finer), a Q-Link moves it to another track, a finger can drag it.
- **End**: a wheel press, Copy again or the release of a drag places it (one undo step, on the grid). - puts it back.
- Afterwards the view is exactly as before: no mode stays behind.

## 5. Keys
The panel's keys, with their Shift functions (the red labels):

| Key | Function | Shift |
|---|---|---|
| Main | the Song view | Grid: the Session (held: the pads launch clips) |
| Program Edit | the Devices view | Swap: the Browser on the device's presets |
| Browse | the Browser | Save: save the Set |
| Track Mix | the Mixer | Pad Mix: Track I/O |
| Track Mute | mute the selected track; held: the pads are tracks | solo the selected track |
| Next Seq | the next locator (Session: scene) | the previous locator (scene) |
| Menu | Home (again: back) | Settings |
| Tap Tempo | tap the tempo | the Tempo page |
| Step Seq | - (dark: no function) | the Automation Mode on / off |
| TC | quantize the clip or the notes | record quantize on / off |
| Sampler | Live's loop = the time selection or the clip | Live's loop on / off |
| Sample Edit | the Clip view | Q-Link Edit: assign user Q-Links |
| Rec | record-ready: the next Play records (again: off) | arm the selected track in Live |
| Overdub | Live's MIDI overdub on / off | an automation pass on / off |
| Stop, Play | stop, play | |
| Play Start | play from the start | play from the loop start |
| Undo | undo (the message line names the step) | redo |
| - / + | back / the view's Add | the selected device's previous / next preset or sample |
| Q-Link | the next Q-Link bank | the previous bank |
| Copy | pick up a copy | Delete (asks first) |
| Erase | clear, on release (asks first); held + a Q-Link: that parameter to its default | |
| Full Level | the pads at full velocity (again: off) | Half Level |
| 16 Levels | the last pad at 16 velocities (again: off) | Notes: the pads' notes and the Set's scale |
| Note Repeat | repeat while held (Q-Link 1: the rate) | Latch |
| Pad Bank A-D | the pads' page: Drum Rack window, octave or scenes | |

- A key that does nothing in the focused view stays dark. Keys that act on Live (Play, Stop, Rec, Overdub, Undo, Tap
  Tempo, Copy, Erase, Track Mute, ...) are dark while Live does not answer.
- Play, Rec and Overdub light as Live's state: Rec blinks while record-ready, Play blinks while Live waits for
  Link's bar.
- **The Power key** asks the Power off question (Cancel returns); held 6 s it cuts the power at once, as on the MPC.

## 6. Views

### 6.1 Song (Main)
The arrangement: every track as a lane with its clips, groups foldable, return tracks and Main at the end, the ruler
on top with the locators and the loop brace.
- **Touch**: tap selects a track; a double tap on a clip of the selected track opens the Clip view, elsewhere Track
  level; drag scrolls (up / down the tracks, sideways the time); pinch zooms the time and the lane height. On the
  ruler a tap sets the playhead (Play starts there) and a drag makes a time selection in whole bars. Long press: a
  track's name (Colour, Fold, Duplicate), a clip (Activate, Edit, Duplicate, Copy, Paste after, Colour), an empty
  place (Paste, Locator, MIDI Clip).
- **Clipboard**: Copy in a clip's popup, here or in the Session, holds that clip. Paste places a copy (one undo step)
  at the held place and track, after the held clip, or in a held empty Session slot; in the arrangement what it covers
  is replaced, as a clip dragged there in Live. A Session clip goes into the arrangement as Live's own duplicate; an
  arrangement clip into a slot is made again from its data (notes, loop, markers, signature, name, colour; audio: its
  file, warping, warp markers, gain, pitch), since Live's API has no duplicate that way: its clip envelopes stay behind.
- **MIDI Clip** (an empty place's popup): 4 bars at the held place; 2 or 1 bar when 4 would reach the next clip.
- **Clip length**: lanes tall enough show a clip's length (bars.beats, as Live writes lengths) at its top left.
- **Wheel**: the selected track; Shift: the next / previous group, return track or Main. **Press**: Track level.
- **+**: Add MIDI Track, Audio Track (after the selected track), Return Track.
- **Copy**: with a time selection, its clips copied right after it on every track; else a carry of the selected clip
  (the wheel moves it by the bar, Shift by the beat, Q-Link 4 to another track). **Shift + Copy**: delete the selected
  clip, else the selected track. **Erase**: clear the selected clip's notes.
- **Sampler**: Live's loop = the time selection, else the selected clip. **TC**: quantize the selected clip, else the
  one under the playhead. **Next Seq**: the next locator.
- **Q-Links**: *Navigation* (Position, Zoom, Lane height, Tracks) and *Track* (Volume, Pan, Send A, Send B of the
  selected track).
- **Action row**: Open Track, Fold, Split (at the playhead), Loop = Clip, and Back to Arrangement while Session clips play over the arrangement.
  With a MIDI clip selected, **Transform** and **Generate** open the Clip view's tab of that name on it; with a time
  selection, **Generate** makes a new clip there on the selected track (section 19).

### 6.2 Track level
One track large with its clips, its neighbours as thin strips. Two modes in the action row:
- Each clip's name bar shows its length (bars.beats) left of its name.
- **Select**: the wheel walks the track's clips in time order, a tap selects one, a double tap on a clip's name bar
  enters Edit and on its body opens the Clip view. Shift + wheel: the previous / next track.
- **Edit**: the selected clip can be dragged (also to a neighbour track; red over another clip: a wheel press places
  it, - puts it back), its handles trimmed, its loop set. The wheel does what is lit: Move, Trim start / end, Loop
  start / end, shown at once and placed 0.8 s after the wheel rests or by a wheel press (one undo step; Undo before
  that puts it back); Shift: by 1/16. **Looping** switches the clip's loop.
  - **Trim start / end** (and the handles) move the clip's edges in the arrangement. A clip whose loop is all of it (a
    new MIDI clip) stays one loop: its loop goes with the edge. Otherwise, as in Live, the loop repeats past its end
    or is cut inside it.
  - **Loop start / end** move the loop brace, the bar under the clip (gold in these modes, the moving edge flagged).
    A loop that ends past the clip lengthens the clip until the loop plays once whole, up to the next clip (never
    over it); a shorter loop repeats inside the clip. The loop is never switched off and on by hand for this.
- Ruler: a tap sets the playhead; a drag sets Live's loop on the grid (Shift: 1/16).
- Clips are edited the way Live edits them: lengthening moves the clip's own markers, so the clip keeps all its data.
  An unwarped audio clip cannot be lengthened past its file's ends. A move is Live's duplicate and delete; whether
  automation moves with it is Live's own Lock Envelopes setting.

### 6.3 Clip (Sample Edit, Open Track)
- **Sample Edit** opens the selected clip on the selected track, else its MIDI clip under the playhead, else its audio
  clip nearest the playhead; a track without a clip there opens nothing ("No clip on this track"). The Song's Open
  Track (Track level, a clip selected), a double tap or a wheel press on a clip, and the Session's double tap open it
  too. The Step Seq key has no function of its own (its Shift label, Automation, is the Automation Mode).
- **Pads**: while a clip is edited the pads play notes in the melodic or drum layout, as in every other view; they are
  never step-entry pads.
- **Notes**: a piano roll. Tap selects a note (Shift: adds or removes it), a drag moves the selected notes (time on the
  grid, Shift: fine; pitch by rows), an edge drags their length, a drag on empty space is a box selection, pinch zooms.
  Modes in the action row: Select, Move, Length, Velocity (the wheel and a drag change that) and Draw (a tap adds or
  removes a note). + adds a note after the selected one; Copy duplicates the selected notes; Erase or Shift + Copy
  deletes them; TC quantizes them, else the whole clip. **Fold** shows only the pitches that have notes; **Key** shows
  only the Set's scale. Q-Links: Position, Pitch, Length, Velocity of the selected notes.
- **Audio**: the waveform with its warp markers. The wheel walks the markers; a press picks one up and places it; +
  adds one after the selected one (else at the playhead), with its sample time taken from Live so the audio stays where
  it is; Erase deletes it.
- **Clip tab**: Loop start, Loop length, Start, End on the Q-Links (by the beat; Shift: 1/16; a turn is sent when it
  rests, one undo step), and the clip's loop switch. Looped, End is where the clip ends in the arrangement (a clip
  that is one loop keeps its loop as long as itself) and a Loop length past the clip lengthens it, as Loop end at
  Track level; unlooped, Start and End are the clip's own start and end.
- **Transform and Generate tabs** (MIDI clips, between Notes and Clip): the tools of the extensions (section 19). The
  tab lists the tools; a press or a tap picks one and its result is in Live at once. The pane is then the tool's panel
  (its parameters as cells, the Q-Link bank framed in gold) above the piano roll, which only scrolls and zooms there.
  Q-Links: the parameters (Q-Link key: the next bank); the wheel: the next / previous tool; wheel press: **Apply**
  (one undo step, "Transform: Strum"); -: **Cancel** (the clip as it was; Undo does the same); Re-roll for tools
  that use chance.

### 6.4 Session (Shift + Main)
The clip grid: tracks across, scenes down, the scene column on the right, stop buttons and Stop All.
- **Touch**: a slot's button launches its clip (on an armed track's empty slot: records; else stops the track); a tap
  selects a slot, a second tap opens its clip in the Clip view; a clip dragged to another slot moves there (Shift +
  drag: a copy; onto a clip: it replaces it, as in Live); a scene's button launches it.
- **Long press**: a clip: **Copy** (the clipboard, section 6.1) and **Copy to playhead**, a copy into the arrangement
  at the playhead on the clip's track, which reads **Overwrite at playhead** when it would cover a clip there (no
  question: the label says it); an empty slot: **Paste** when a clip is copied.
- **Wheel**: the scene; Shift: the track (past the last: the scene column). **Press**: launch the selected scene.
- **+**: a new MIDI clip of the Length (free: 4 bars) in an empty slot; in the scene column a new scene. **Copy** carries a copy of the
  clip (or duplicates the scene); **Shift + Copy** deletes the clip or scene; **Erase** clears a MIDI clip's notes.
- **Pads**: Shift + Main held makes the pads launch the 4 x 4 window in the gold frame (a double press latches; also
  the action row's Launch Pads); Pad Bank A-D chooses the four scenes. Live's Session view shows a box around the
  part of the grid the MPC shows.
- **Q-Links**: a clip's Launch Mode, Quantization, Legato, Velocity; a scene's Tempo, Beats, Beat Unit, Colour.
- **Action row**: Record, Length (4 bars, 8, 16, free, 1, 2), Rename, Colour, Duplicate / Insert / Capture (scenes),
  Stop All, Launch Pads; on a MIDI track **Transform** (a clip) and **Generate** (a clip, or an empty slot: a new clip
  of the Length, made by the tool's first result).

### 6.5 Devices (Program Edit)
The device page of the selected track, laid out as Push's: the chain's devices on top, the parameters in 8 columns,
the tracks at the bottom. The data are Ableton's own device banks, read from the Push2 control surface that runs
headless inside Live (see the README). The gold frame marks the four columns the Q-Links turn.
- **Touch**: tap a device to select it (the arrow: the next device); drag the selected device sideways to move it in
  the chain; drag a column up / down to turn its parameter (held: an automation gesture in Live); tap a list entry to
  choose it; tap a track at the bottom to select it.
- **Wheel**: the next / previous device. **Q-Link key**: the next four parameters, through every bank and round again.
- **Shift + Copy** deletes the device; **Shift + Program Edit** opens Swap (the Browser on the device's presets);
  **Shift + - / +** steps through presets or samples in place.
- **Action row**: the device's banks (Ableton's names), Options (the device's switches), Presets (plug-ins), Panel (Max
  devices), On, Move < / Move >.
- **Presets** (plug-ins): the Browser on the plug-in's own preset library (also Shift + Program Edit): its folders, then
  Favourites and Rated (the hearts and stars the plug-in's own browser keeps: Serum 2's stars, Arturia's, Vital's,
  Nexus's and Native Instruments' favourites; shown at the right of each preset, read only, never changed), Authors
  and Tags where the presets name them, and a search over names, authors, tags and folders. A press loads the preset
  into the device (one load at a time, the newest pick wins); walking the list loads nothing, so a sound changed in
  the plug-in is never overwritten by passing over a preset. **Auto Load** (off unless chosen, kept): the preset the
  cursor rests on loads too. Each load is one undo step "<track>: Preset <name>"; the device row and the message line name the preset the device has (Live
  cannot show it). Sources: VST3 and Audio Unit presets; VST2 programs and banks (.fxp, .fxb) and NKS presets, by
  the plug-in's id in them, where its VST3 or AU version takes them (found out once per plug-in version by loading
  two of them and comparing Live's parameters; a plug-in that shows no parameters cannot be checked); the own files of
  Serum 2, Vital, Diva and Valhalla; Arturia's preset files (checked the same way). The helper indexes them on the Mac; a preset is loaded through one preset file per
  plug-in in the User Library (Live Remote/Plug-in Presets), which Live reads at each load and never applies by
  itself. A VST2 device cannot take presets in Live: the page says which version is needed; a plug-in whose presets
  failed their check says so too.
- **Graphics**: for many devices the page shows the device's visualisation. Some are drawn on the MPC from the
  parameter values (filter and EQ curves, LFOs, envelopes, waveshapers); others are Live's own images, sent by Live
  over its real-time channel and forwarded by the helper.
- **Max for Live devices** show their own panel (the patcher's presentation) instead of the bank columns, scaled to the
  frame: dials, sliders and number boxes can be dragged, buttons, toggles, tabs and menus tapped. Controls without a
  Live parameter and what Max draws at run time (jsui, scopes, meters) are not interactive. Encrypted devices keep
  the banks. Panels are built once per file and cached on the Mac and on the MPC.

### 6.6 Mixer (Track Mix)
Channel strips: fader, pan, sends (in Large and Full), mute, solo, arm.
- Drag a fader, pan or send to turn it (Shift: finer; held: an automation gesture). Tap M, S or the arm button.
- **Wheel**: the selected track (Shift: by four). **Press**: the track's devices. **+**: a new return track.
- **Q-Link key / Banks**: *Track* (Volume, Pan, the first two sends), the further sends by four, then the Volumes and
  the Pans of four strips.
- **Track I/O** (Shift + Track Mix): the track's input type and channel, output type and channel, monitoring (In,
  Auto, Off) and arm, by touch, wheel or Q-Links.

### 6.7 Browser (Browse)
Live's browser: its places, folders, Collections (colour tags) and Recents.
- Tap selects (and previews). A double tap or a wheel press opens what holds more (a folder, a pack, a device with
  its presets) and loads a leaf (a preset, a sample, a plug-in); the action row's **Load** loads the selected entry,
  also a device itself. The wheel walks the list (Shift: a page), + goes into a folder, - out of it.
- A load goes onto the selected track, as Live loads onto its selected track; Live itself adds a track when the entry
  does not fit it (an instrument on an audio track), and that track becomes the selected one.
- **Search**: an on-screen keyboard; the results stay tappable.
- **Load to New Track**: a new MIDI or audio track after the selected one, with the entry loaded.
- **Swap** (Shift + Program Edit): the Browser on the selected device's presets; Load replaces the device, Previous
  / Next step through the presets in place. On a plug-in with presets: its Presets (section 6.5).
- A plug-in's VST3 and Audio Unit presets are its children (a plug-in that holds presets opens like a folder; Load
  in the action row loads the plug-in itself). Live Remote's own preset files and their folder are never listed: a
  plug-in whose only child is its Live Remote preset file is a plain entry that loads.
- Q-Links: Preview Volume, Jump to the next / previous initial.

### 6.8 Tempo (Shift + Tap Tempo)
Tempo, Signature, Metronome, take Length (Free, 1, 2, 4, 8, 16 bars), Rec Quantize, Key and Scale; Punch In / Out and
Scale Mode in the action row; the beat lights take tapped tempo in Large and Full. While Rec waits (record-ready) the
Q-Links are the take's: Length, Mode (New, Overdub), Rec Quantize.

### 6.9 Notes (Shift + 16 Levels)
The pads' notes: Key and Scale (the Set's scale in Live), Layout (rows a fourth or a third apart, or Sequential) and
Notes (In Key or Chromatic). Pad Bank A-D chooses the octave, or on a Drum Rack which 16 of its pads.

### 6.10 Q-Links (Shift + Sample Edit)
Sixteen user slots (four pages of four), each any parameter of any track: a device's (inside racks too) or a track's
volume, pan or send. The slots are stored in the Set and saved with it.
- **Assign** (lit): touch a parameter (device page, Mixer, or in Live's window), then touch a Q-Link or tap a slot.
  Hardware: wheel to a slot, press. Erase (or Clear) empties the selected slot; - turns Assign off.
- A slot names its parameter by place and name and finds it again when tracks or devices move; a parameter that is
  gone shows "Missing".

### 6.11 Home (Menu)
Every view as a tile (its key under the name), the extensions' pages (section 19), Help, **Exit Live Remote** (back to the MPC app; asks first) and
**Power off** (switches the MPC off as its own Shut down does; asks first). The status bar's view name opens Home too.

### 6.12 Settings (Shift + Menu)
- **Pads**: Pad Colours (Rainbow + Keys, Rainbow, Piano), Pads follow Key.
- **Display**: Colour Brightness (how bright Live's colours look, 1-7).
- **Selection**: Follow Live.
- **Connection**: the Mac's address, Live, the helper, the script's and Live's versions.
- **Audio from Live**: on / off, Channel (which of Live's audio channels), Buffer (Auto, or 40-300 ms), Output (the MPC's
  outputs or paired headphones), State.
- **Bluetooth**: Devices (the Bluetooth page), Headphones Volume.
- **Editing**: Confirm deleting; Leaving unapplied tools (Ask, Apply, Discard: section 19).
- **About**: the build.
The rows with gold numbers are on the Q-Links (three banks); Erase + a Q-Link sets a row to its default.

### 6.13 Help (?)
Four tabs: **This view** (the focused view's controls, as the view is now), **Keys** (the panel drawn with every key
numbered, Shift showing the red functions, the pads in their current colours), **Screen** (the status bar and the
frame) and **Glossary**. ? again or - closes Help; the wheel turns its pages. Keys that play, move or open a view keep
their meaning (Help then shows the new view); editing keys do nothing while Help is open.

## 7. Pads
- **Notes**: the pads play the selected track through the MIDI port "Live Remote" (Live's input of that name with Track
  on). With a Drum Rack, the pads are its pads, in the chains' colours. Otherwise they play notes In Key or Chromatic, in
  the chosen Layout.
- **Colours** in the melodic layouts (Settings > Pad Colours):
  - *Rainbow + Keys* (default): the hue by scale degree, the root red; a piano's black keys darker and less saturated;
    notes outside the scale (Chromatic) a dim tint.
  - *Rainbow*: the hue by scale degree alone.
  - *Piano*: the root in the track's colour, white keys amber, black keys blue.
  A playing note is white on every pad that plays it. The colours are computed in OKLCH for even hue steps at one
  lightness and sent as linear drive, since the pad LEDs are linear in their drive.
- **Velocity**: passed on as the panel reports it. The pad response (sensitivity, threshold, curve) is the MPC app's own
  setting (Menu > Preferences, Hardware) and applies to Live Remote too. Full Level, Half Level and 16 Levels work as
  on the MPC.
- **Note Repeat**: held, or latched (Shift); Q-Link 1 sets the rate while it is held.
- **Other pad modes**: Track (Track Mute held: the pads are tracks), Launch (Session). The Clip view has none: the
  pads play there too.
- **Key and the pads' In Key** are two switches: the piano roll's Key (Clip view) and the pads' In Key / Chromatic
  (Notes page). **Settings > Pads follow Key** links them; then either switch sets both. Neither ever writes Live's
  Scale Mode; that is the "Scale Mode" button on the Tempo and Notes pages.

## 8. Q-Links
Owned by the focused view and always named in the strip. Banks belong to the view and are remembered per view.
Slow turns are fine (Shift: finer), fast turns coarse. A touch is Live's automation gesture: Live writes automation
while a Q-Link is held (when it records) and returns to the automation at the release, as with a mouse (Touch).

## 9. Recording
- **Rec** makes Live Remote record-ready (Rec blinks); the next Play starts a take: Live's own Arrangement Record, with
  the length and mode set on the Tempo page (or on the Q-Links while record-ready). A fixed length shows in the status
  bar. The clip is drawn while it records; at the end it is selected and in view.
- **Shift + Rec** arms the selected track in Live. With Live's Exclusive Arm, the message line names the tracks that
  were disarmed.
- **Overdub** is Live's MIDI overdub. **TC** quantizes; **Shift + TC** is Live's Record Quantization.
- **Auto Arm** (beside Rec in the status bar) is Live's Automation Arm: a take writes the controls you turn.
- **Automation pass** (Shift + Overdub): Live records automation only, no notes or audio; the armed tracks' inputs are
  off until it ends. Again: punch out. It is undone in two steps: the recording, then the pass's inputs; Live's history
  is never left with a track at No Input (an undo or redo that reaches the input steps goes on past them).
- **Punch In / Out** (Tempo page): a take records only inside the loop brace.

## 10. Automation
- **The Automation Mode** (Shift + Step Seq, the status bar's AUTO, or Exit Automation in the action row) is a layer,
  like Live's A key: switching it never changes the view, the level, the focus or the scroll.
  - **On the clips**, as Live's main automation lane: the envelope is drawn over the track's clips in the track's own
    row, the row's height its value range. The clips stay under it with their colour strip and name bar, their bodies
    dimmed, their notes and waveforms dark. A track without automation stays as it is.
  - **Song**: the parameter's name sits at the left edge of the clip area, right of the track headers, on every
    automated lane at any lane height, and stays there when the timeline scrolls: a small label on a dark backing,
    red-tinted automated, grey overridden.
  - **Track level**: the track's clip lane with the envelope over it and Live's breakpoints as rings; the chooser at the
    lane's left under the clips' name bars (state, Device > Parameter, value). The selection frame, Edit's handles and
    the loop bar are drawn over the envelope; taps and Edit work on the clips as always. **< Param / Param >** step through the track's automated parameters; **Pin** keeps the lane on one
    parameter, else it follows the parameter touched last.
  - **Q-Link strip**: each automated slot shows two bars of its curve around the playhead.
- **What a lane shows**: the parameter touched last on that track (device page, Mixer, Q-Links, or clicked in Live)
  when it has automation, else the track's first automated parameter.
- **Colours**: red automated, grey overridden (its held value dashed), as in Live.
- **Where the curves come from**: Live's API reports each parameter's automation state but not its arrangement
  envelope. The curves are read from the saved Set (.als) whenever it is saved (by the helper, outside Live), matched to
  the open Set, and drawn as Live joins them (in the parameter's range, with the saved curve controls). A plug-in's
  values are saved in its parameter's MIDI controller range and a Max parameter's in its own range; both are mapped
  onto the range Live's API reports. What Live plays
  since then is drawn over it. A stretch that may differ from the saved Set (Live plays another value there, or the
  parameter was automated after the save) is **hatched**.
- **Re-Enable** (the status bar's arrow, lit while something is overridden): Live plays all automation again.
- **Reset**: Erase held + a Q-Link touch (or a tap on its slot) sets that parameter to Live's default, as a named undo
  step. On an automated parameter this overrides the automation, as turning it would. Live Remote's own slots have
  defined defaults (e.g. the Tempo page: 120 BPM, 4/4, metronome off). Lists and switches have none.
- Live Remote does not edit or delete automation points: Live's API has no access to arrangement envelopes.

## 11. Audio from Live
- Live's audio plays on the MPC's own outputs, over **Ableton Link Audio**: `lrlink` on the MPC is a Link peer that
  receives one of Live's audio channels (Settings > Channel) and plays it on the MPC's audio card, which is free while
  the MPC app is stopped.
- **Buffer**: Auto adapts to the network, or a fixed 40-300 ms. Longer is safer over Wi-Fi, shorter plays earlier.
  Settings > State shows what the audio does (playing, the lowest buffer, dropouts) or why it does not.
- **Link is the user's switch.** Turning Audio on switches Live's Link on once; switched off in Live, the audio pauses
  ("Paused: Link off in Live") and is not switched on again behind the user's back. `lrlink` joins Link only after
  Live's Link is on, so it takes Live's tempo.
- Wi-Fi power saving is off while Live Remote runs (it would deliver packets in bursts) and restored afterwards.
- The MPC's volume knob acts on its wired outputs in hardware.

## 12. Bluetooth headphones
- Settings > Audio from Live > **Output**: the MPC's outputs or paired headphones. The **Bluetooth page** (Settings >
  Devices, or a wheel press on Output) lists My Headphones and Found devices; a tap on a found device pairs it and makes
  it the output; paired headphones offer Use for Audio (or Use the MPC's Outputs), Forget, Cancel. A pairing that asks
  for a passkey shows it.
- `lrbt` talks to BlueZ over D-Bus (A2DP source, SBC up to bitpool 53, delay reporting); `lrlink` encodes what it plays
  to SBC and streams it, paced by the audio card's clock. When the headphones stall (out of reach) or disconnect, the
  audio moves to the MPC's outputs at once and back when they return.
- The radio is on only while needed (headphones are the output and Audio is on, the Bluetooth page is open, or a pairing
  runs). A search takes the radio Wi-Fi shares, so it runs in bursts (10 s search, 10 s rest, four times) while the page
  is open. At exit the MPC app's Bluetooth state is restored.
- **Headphones Volume**: headphones with AVRCP absolute volume set it themselves and stay in step with their own
  buttons; others are scaled in software before encoding. Settings, or Q-Link 1 on the Bluetooth page.
- Headphones play later than the wired outputs by their own buffer (they report it; Settings shows it): fine for
  listening and mixing, the wired outputs are better for playing the pads against Live.

## 13. Deleting and the confirm sheet
Erase on notes (a clip's, or the Clip view's selected notes) and Delete (Shift + Copy) of clips, tracks, devices and
scenes ask first: "Delete track Bass 2?". Cancel is selected first. The same key again confirms, - or any other key
cancels; the wheel walks Cancel / Confirm / Don't ask again. **Don't ask again** turns Settings > Confirm deleting off.
Warp markers and user Q-Link slots are removed without a question. Erase acts on its release, and only when no Q-Link
was touched while it was held.

## 14. Undo
Live has one undo history. One MPC Undo / Redo is exactly one of Live's steps; each is named after the MPC action it
belongs to (the message line names it on Undo). A take's loop passes, a load into a new track and an automation pass
are undone step by step as in Live ("Undo: Bass 1: Recording" per pass). Each action reads only what it can change (a
mute: that track's mute; a Q-Link turn: that parameter; a note edit: that clip's notes), so an undo whose change none
of the latest MPC steps explains (the Mac's) is "Undo (in Live)". The MPC opens a step only around its own change, so a step never takes later edits with it: a gesture ends 0.5 s after its last
change, a touched control when it is let go (or 8 s after its last change if the release is lost). Some settings the
MPC writes are outside Live's undo history (Scale Mode, Record Quantization, a group's fold, the insert marker, the
drum pad choice, the user Q-Links).

## 15. The playhead and Live's selection
While Live is stopped, the MPC's playhead is Live's insert marker (where Live's Play starts, as after a click there);
Play from the playhead starts there. While playing, a jump writes Live's song position. This keeps Live's selected
track where it is: Live moves its selection when a script writes the song position while stopped. Live refuses an
insert marker or position past the song's end ("Not done: past the song's end").

## 16. The panel and power
- `lrmpc` is the front panel's host while it runs: it takes the panel's session over from the MPC app at start, keeps it
  alive, paints every light at once, and gives the panel back (every light off, the session ended) when it exits, so the
  MPC app finds a free panel.
- Live Remote never writes a setting the panel keeps in flash (pad curves, calibration): each such write erases the
  panel's settings sector, which wears it and stalls the panel. It sends only the session claim, the keep-alive, the LEDs
  and the pad colours.
- **Exit Live Remote** (Home) ends Live Remote and starts the MPC app again. **Power off** (Home, or the Power key)
  switches the MPC off cleanly: every service stops and every drive is unmounted; the MPC app starts as usual at the next
  power on.

## 17. Live's state shown on the MPC, and what is never changed
- Mute, solo, arm and monitoring on every track, in every view; play state and position in the status bar and on the
  keys; recording in the clip itself; the Q-Link bank; what is carried; the connection (with the reason when Live does
  not answer).
- **The Push 2 slot is Live Remote's.** The device pages need Live's Push2 control surface, running invisibly on the
  "Live Remote Devices" ports. A Push 2 or Push 3 cannot be used at the same time.
- Live Remote never changes Live's preferences (apart from switching Link on once when Audio from Live is turned on), Lock Envelopes, Live's selection (unless Follow Live is on), or the Scale
  Mode (except through the Scale Mode buttons).

## 18. Architecture
- **LiveRemote script** (Python, in Live): the model (structure, clips, notes, devices with banks, mixer, browser,
  Session grid, automation), the MPC's commands, undo steps, the headless Push2 device model.
- **Helper** (Mac): the only process on the network. It relays the script's state to the MPC and the MPC's commands to
  the script, provides the MIDI ports "Live Remote" (pads) and "Live Remote Devices" (the Push2 slot), receives Live's
  device images over its real-time channel, computes waveform peaks, builds Max panels and reads saved automation.
- **lrmpc** (MPC): all drawing and input; `lrlink` (Link Audio and Bluetooth audio), `lrbt` (Bluetooth), `lrwifi` (Wi-Fi
  power saving), started together by `lrmpc.sh`, which stops the MPC app first and starts it again afterwards.
- Protocol: `common/lr_proto.h` and the header of `live/LiveRemote/__init__.py`. Front panel codes:
  `mpc/mapping/panel_map.md`.

## 19. Extensions
Tools that compute notes run on the MPC as extensions: the built-in MIDI Tools (Live 12's transformations and
generators, as Live's manual describes them) and shared objects in `/data/liveremote/ext/`. The interface, its
extension points and how to build one: [extensions.md](extensions.md).
- **Where**: the Clip view's Transform and Generate tabs; the Session's Transform / Generate (a clip) and Generate (an
  empty slot); the Song's Transform / Generate (a selected clip) and Generate (a time selection on a track).
- **Immediate**: the clip as it was is kept; every change of a parameter, Re-roll, a button or another tool writes the
  new result into Live at once (at most ten times a second while a Q-Link turns), so it is heard while it is shaped.
- **Apply** keeps it as one undo step in Live, named after the tool ("Transform: Strum", "Generate: Rhythm").
  **Cancel** (-, the action row, Undo) takes it back: the clip's notes come back exactly (their ids too), a new clip
  is deleted. Live keeps writes made seconds apart in steps of their own, so at the session's end the script undoes
  its steps, one per tick, until the clip is as it was (at most one undo per write); Apply then writes the last result
  as one named step. The MPC waits for that ("XS ending" while it lasts) and then says "Applied" / "Discarded".
- **Leaving otherwise** (another view, track or tab, Exit, Power off, or an edit that would make another undo step,
  which waits in the script meanwhile) asks **Apply / Discard** on a sheet, or does what Settings > Leaving unapplied
  tools says; the sheet's "Don't ask again" makes its answer that setting. Live is never left half done: lrmpc ending
  without a word applies the setting (Ask: Discard), and the script ends a session whose MPC went silent the same way.
  A change made in Live's own window while a tool is open stays: the undos stop short of it, Apply sets the result
  over the clip as it is then, Cancel writes the original notes back, each as one step.
- **State**: an extension may keep state for every Set or for the open Set only; it is kept on the MPC by the Set's
  file and never written into the Set.
- **Pages**: an extension can have a page of its own over both panes, drawn by itself (its artwork, its controls), with
  its buttons on the action row and its own Q-Link banks: a page alone is a tile on Home; a Generate (or Transform)
  tool can open its page in place of the parameter cells, and its session (Apply, Cancel, the leave sheet) is the
  same. A Generate page can offer **Keep + Next** among its own buttons (Melody Gen does): Apply, the clip's time again right after it on every track (Session: its
  scene; or the clip alone), never over another clip, and the page goes on in the clip's copy with a new roll
  (extensions.md, section 5).

### Planned extension points (not built)
Ideas for further points; the interface is open for them, nothing of this exists yet:
- **Automation shapes**: an LFO, a ramp or random steps written into a clip's envelopes or over a time range.
- **Q-Link pages**: a macro that morphs between snapshots of several parameters; an XY pad over two parameters.
- **Structure tools**: locators from where clips change, scenes from the arrangement's sections, a song form laid
  out as locators.
- **Browser sources**: favourites, and samples similar to the selected one, as places in the Browser.
- **Status-bar widgets**: a small readout of the extension's own in the status bar.
- **Audio-clip tools**: slice an audio clip to a MIDI clip with a Drum Rack; warp markers from its transients.
