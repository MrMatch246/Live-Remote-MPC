# MPC One+ front panel (MPC OS 3.10)

The panel is an internal USB-MIDI device (09e8:0056 "MPC One +", ALSA `/dev/snd/midiC0D0`). It sends without
any init.

## Inputs
Buttons: note on `90 nn 7F` press / `90 nn 00` release, except Rec/Stop/Play which are CCs (`B0 nn 7F/00`).

| Button | in | LED | | Button | in | LED |
|---|---|---|---|---|---|---|
| Main | n34 | 34 | | Step Seq | n29 | 29 |
| Browse | n32 | 32 | | TC | n0C | 0C |
| Track Mix | n74 | 74 | | Sampler | n7D | 7D |
| Track Mute | n2B | 2B | | Sample Edit | n06 | 06 |
| Next Seq | n2A | 2A | | Program Edit | n02 | 02 |
| Menu | n7B | 7B | | Rec | cc77 | 49 |
| Tap Tempo | n35 | 35 | | Overdub | n50 | 50 |
| Shift | n31 | 31 | | Stop | cc75 | 51 |
| Undo | n43 | 43 | | Play | cc76 | 52 |
| − | n37 | 37 | | Play Start | n53 | ? |
| + | n36 | 36 | | Full Level | n27 | 27 |
| Q-Link button | n00 | 00 | | 16 Levels | n28 | 28 |
| Bank A–D | n23–n26 | 23–26 | | Copy | n7A | 7A |
| Erase | n09 | 09 | | Note Repeat | n0B | 0B |

- Q-Link 1–4 (top to bottom): touch `90 54..57 7F` / release `80 54..57 00`; turn `B0 10..13 vv`, an **absolute**
  value 0–127 that sticks at the ends. Writing `B0 1x vv` to the panel sets the value (used to re-centre).
- Data wheel: `B0 64 01` per step right, `B0 64 7F` per step left; press `90 6F`.
- Pads: channel 10, `99 nn vv`, poly aftertouch `A9 nn vv`, release `89 nn 00`. Standard MPC note map:
  pads 1–16 = 25 24 2A 52 28 26 2E 2C 30 2F 2D 2B 31 37 33 35 (hex).

## Outputs
- Button LEDs: `B0 <LED> v` with v = 0 off, 1 dim, 3 bright.
- Pad RGB: `F0 47 7F 56 65 00 04 <pad> <r> <g> <b> F7`, pad = printed PAD number - 1 (PAD 1 bottom
  left = 0, row by row upward to PAD 16 = 15), r/g/b 0..127. Q-Link/bank indicators: CC 5A–5D, 23–26 (unverified).
- The MPC app also sends `F0 47 00 56 52 00 04 .. F7` every 4 s: the keep-alive of its host session (below).

## Ports and the host session
- ALSA `hw:0,0,0` "Public" (cable 0), `hw:0,0,1` "Private" (cable 1), `hw:0,0,2` "MIDI Port". Every port takes every
  message; the panel's own answers (sysex) come on Private. The codes above are the Public port's.
- `F0 47 7F 56 62 00 01 <flags> F7`: with bit 0 or 1 set it ends any host session, switches every light off (keys and
  pads) and sets where input goes: bit 1 Public (absolute Q-Links, Rec / Stop / Play as CC 77 / 75 / 76), bit 0
  Private (relative Q-Links, transport as notes; bits 5 and 6 choose that). No flags (the panel's start, a lapsed
  session): Public. The MPC app sends 0x65; lrmpc 0x02.
- `F0 47 00 56 52 00 04 <id 4 x 7 bits> F7`: keep-alive; the answer `F0 47 7F 56 53 00 05 <holder's id> <r> F7` on
  Private: r = 2 new session, 1 the same, 0 another id holds it. A session without keep-alive for 10-20 s ends (a 10 s
  tick); after the MPC app's 0x62 the panel then switches every light off and the flags go back to none (Public).
- Other sysex the MPC app sends at its start: `F0 7E 00 06 01 F7` (identity), `41 00 00` (asks which buttons are
  held), `42 00 18 ...` per LED (its colour table: entries `00 <led> <index 0..5> <value>`), `5A 00 20 ...` (pad
  configuration). The panel keeps them while it is powered; lrmpc relies on the MPC app having sent them.
- The pads' LEDs are linear in their drive (value x 2 x a per-channel calibration / 127 into a 7-bit PWM, no gamma).
