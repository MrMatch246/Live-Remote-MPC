# Third-party notices

Live Remote is licensed under the GNU General Public License, version 2 or (at your option) any later version
(`LICENSE`). It builds on the components below. Each keeps its own licence; the full texts are in the files named
here (submodules: after `git submodule update --init --recursive`).

| Component | Version | Used in | Licence | Licence text |
|---|---|---|---|---|
| [Ableton Link](https://github.com/Ableton/link) | 5.0b3 (`third_party/link`) | `lrlink` on the MPC (Link and Link Audio) | GPL-2.0-or-later | `third_party/link/LICENSE.md`, `third_party/link/GNU-GPL-v2.0.md` |
| [Asio](https://think-async.com/Asio/) (standalone, bundled with Link) | 1.38.2 (`third_party/link/modules/asio-standalone`) | `lrlink` (through Link) | BSL-1.0 | `third_party/link/modules/asio-standalone/LICENSE_1_0.txt` |
| [SBC library](https://git.kernel.org/pub/scm/bluetooth/sbc.git) (BlueZ) | 2.2 (`third_party/sbc`) | `lrlink`, `lrbt` on the MPC (Bluetooth headphones) | LGPL-2.1-or-later | `third_party/sbc/COPYING.LIB` |
| [zlib](https://github.com/madler/zlib) | 1.3.1 (`third_party/zlib`) | the Mac helper (reading Live Sets) | Zlib | `third_party/zlib/LICENSE` |
| [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) (inMusic Brands, Inc.) | commit febd2ca (`sdk`) | the launcher plugin (`launcher/Live Remote`), the build tool chain | MIT | `sdk/LICENSE` |
| [Inter](https://github.com/rsms/inter) typeface (The Inter Project Authors) | 4.1 (`third_party/fonts/inter/InterVariable.ttf`) | the MPC's screen font, rasterized into `lrmpc` at build time | SIL Open Font License 1.1 | `third_party/fonts/inter/LICENSE.txt` |
| [zig](https://ziglang.org) (via the `ziglang` Python package) | 0.17.1, downloaded at build time, not distributed | cross compiler | MIT | (in the downloaded package) |

Notes:
- `helper/win/plat_win.c` contains a small spin lock and condition-variable notifier written to match the memory
  layout of Boost.Interprocess's spin emulation (`boost/interprocess/sync/spin/`), Boost Software License 1.0
  (https://www.boost.org/LICENSE_1_0.txt).
- Live Remote loads parts of Ableton Live at run time from the user's own installation (Live's Python control
  surface framework, the Push 2 script, Push 3's bank definitions, the Max for Live theme files). None of them is
  included in this repository or in a build.
- A local build can use the Ableton Sans fonts of the user's own Live installation instead of Inter
  (`--ableton-font`). Such a build contains Ableton's fonts and must not be distributed.

## Trademarks

Ableton, Live, Push and Link are trademarks of Ableton AG. Akai Professional and MPC are trademarks of inMusic Brands,
Inc. Max and Max for Live are trademarks of Cycling '74. Other names are trademarks of their respective owners. Live
Remote is an independent project, not affiliated with, sponsored or endorsed by any of them; the names are used only
to describe what the software works with.
