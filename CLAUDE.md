# VRsdr

A VR radio shack for Meta Quest 2: listen to radio and walk through the spectrum.
This repository is `vrsdr-server`, the receiving half, and nothing else: the owner moved the
Godot scripts and their tests out of it (2026-12-31). They live in `~/VRsdr` on the Arch PC
(`test_godot/` the project, `tests/`, `receiver_source/` the models; see its `README.md`),
a Git repository of its own since 2026-12-31 (`barbless1/vrsdr-game` on GitHub). There too, the owner commits and pushes. If it
has uncommitted changes, copy the project before changing it.
Read `INDEX.md` (code map, protocol) and `README.md` (install, run) before changing code.

## Setup of the machines

- Development: Arch Linux, Godot 4.8 (the Godot app is a separate project, not in this repo).
- Two radios: an SDRplay RSP1, mainly for shortwave, and a HackRF One for the rest. Both
  must keep working: gains are reached by role (`ROLES` in `source_controls.cpp`).
- The radio computer runs SDR++ Server and vrsdr-server: a Fedora laptop (RSP1). The Arch
  PC has been used with the HackRF.
- Target headset: Meta Quest 2 (standalone `.apk`).

## Architecture (as built)

    RSP1 or HackRF -> SDR++ Server -> localhost:5259 -> vrsdr-server -> Wi-Fi:5260 -> Godot (GDScript)

- All DSP runs on the laptop. The headset gets 48 kHz audio and spectrum rows.
- This replaced the first plan (a C++ GDExtension on the headset linking SDR++). Where an
  older spec still says GDExtension, follow this file unless the owner decides otherwise.
- SDR++ is used for its DSP headers only, pinned by `SDRPP_COMMIT` in `CMakeLists.txt`.
  After configuring, its sources are in `build/_deps/sdrpp-src`.

## Build and test

    sudo pacman -S --needed base-devel cmake git libvolk fftw zstd glfw
    cmake -S . -B build && cmake --build build -j
    ctest --test-dir build --output-on-failure

- `end_to_end` exists only if `sdrpp` and `python3` are found when CMake configures. If a
  test or step was skipped, say so instead of reporting that everything passed.
- Windows is supported too (MSYS2 UCRT64, README "Windows"): keep system calls in `net.cpp`
  and `main.cpp`. `end_to_end` runs on Linux only, but takes any program: a script that
  starts the `.exe` in Wine works for vrsdr-server and for `--sdrpp`.
- The app: `python3 ~/VRsdr/tests/run_tests.py --godot PATH` (needs the built server).
- Manual check: `tools/listen.py` (README, "Check the stream without the app").

## How to work

- Small slices that can be tried right away. Never a large untested multi-file drop.
- Verify before citing: read the SDR++ header, the XR Tools script or the official docs
  before using a class, signal or option. Mark anything unconfirmed `[UNVERIFIED]`.
- Upstream `AlexandreRouma/SDRPlusPlus` only. Keep GPL-3.0 compatibility.
- Stack: C++17 server; Godot 4.8, GDScript, Compatibility renderer. No Unity, Unreal or C#.
- Push back when an idea threatens the Quest 2 frame budget (72 Hz, 13.89 ms). Waterfall:
  one `Image` and one `ImageTexture` updated in place, never recreated per frame.
- Sending to the app must never block the receive loop.
- The owner commits and pushes: never do either, only change the files.
- Update `README.md` and `INDEX.md` with every change, and `~/VRsdr/README.md` for the app.
- A change to the message format raises the protocol version on both sides.
- Finish a step with: what now works, the commands to verify it, pass criteria, real traps.

## State at version 0.3.0

Works: AM, USB, LSB, FM (mono, added after 0.3.0); RDS (after 0.3.0); tuning; bandwidth; squelch and level; LNA gain, IF gain, IF AGC and
sample rate; spectrum on/off; WAV recording; search for the next station (after 0.3.0);
Windows (after 0.3.0: all tests passed under Wine 2026-12-31 with the official Windows SDR++; never
tried on real Windows).

The owner has heard the radio in Godot and turned the tuning knob by hand in VR, streamed
from the Arch PC to the headset (WiVRn): the frequency follows the knob, and a knob held still stays put.
The tests use a simulated radio and headless
Godot; `control_panel.gd` has no test. Not yet
verified: radio controls on the RSP1, and on the HackRF anything but `rf_gain` (heard to
work 2026-12-30; its amp, "Amp Enabled", overloads on strong FM stations), the app running on the Quest
itself, and the server on Fedora. `vrsdr_client.gd` creates new arrays for incoming audio; its cost on the Quest
has not been measured.

## Next task: try the source knob by hand

The app project has the owner's own desk (`3D_models/desk.blend`, scaled by `make_desk.py`),
a metal shelf and one receiver, `receiver/receiver.tscn`, that can be carried by its
handle. A knob clicks between the SDRs (HackRF, RSP1). The owner tried one receiver per SDR
and decided against it: do not bring it back. The models come from Blender scripts outside
both projects (`~/VRsdr/receiver_source` on the Arch PC). The owner has used the receiver in
VR and finds it natural. New and only tested with simulated hands and radios: the source knob.

- The RDS decoder, `rds_decoder/rds_decoder.tscn` (`rds_screen.gd`), works: POWER switch,
  DISPLAY knob (brightness), lamps, and live RDS while its cable is in a receiver. One
  digital screen: the owner did not want needles. The hands were tested in
  simulation only; the RDS on real stations (HackRF, 2026-12-31): 99.4, 101.8 and 104.6 MHz
  work with `rf_gain` 32, 94.3 MHz is too weak for RDS on this aerial. Model: `make_rds_decoder.py`, which also writes `3D_models/rds_decoder.blend`.
- Every control that is visible must work: the owner tried the decoder's switch when it was
  decoration, and the hand took the receiver's knobs instead. `grab_distance` is 0.16 in
  `player.tscn` for that reason.
- The solar screen, `solar_screen/solar_screen.tscn` (`web_picture.gd`), stands on the desk's
  upper board, far right: N0NBH's picture from hamqsl.com, at most one download an hour (his
  request). Not yet seen in the headset. Model: `make_solar_screen.py`.
- The audio screen, `audio_screen/audio_screen.tscn` (`waterfall.gd`), stands in the middle of
  the upper board: waterfall of the sound, FFT on the server. Not yet seen in the headset.
  Model: `make_audio_screen.py`.
- The scanner, `scanner/scanner.tscn` (`scanner_box.gd`), stands right of the receiver, its cable
  in the right-hand DATA socket. SCAN listens 3 s to each station found and goes on; STOP says
  "x stations found"; then UP and DOWN go through them; CLEAR forgets them. The server searches
  (`Seeker`). Tested with simulated bands and a simulated finger only: not yet in the headset,
  nor on a real aerial, where the thresholds (`shapeOf`) may need adjusting. The memory is lost
  when the app closes. Model: `make_scanner.py`.
- Two items never share a place (`clearance` in `portable_radio.gd`).
- **Next (asked for 2026-12-31): the spectrum room**, a big room with a curved radio spectrum
  around the player, the other part of the shack. The server computes; `waterfall.gdshader`
  (rows used in turns, one texture updated in place) is meant to be reused.
- The RSP1 cannot work on the Arch PC (no SDRplay module in its SDR++).
- Then: the RSP1 on the Fedora laptop (AGC, IF gain, shortwave).
- Details and the reasons for the FM numbers: `INDEX.md`, "Receiver chain".

## After that

1. Spectrum zoom (the app asks for a frequency window, the server computes it).
2. The Quest app itself.

## The app the owner wants (design guidelines)

- A shack with a desk, a chair and a shelf of items.
- Receiver: connects to the radio; only tunes and plays audio, no spectrum.
- Items that plug into it with imaginary data cables, plus power cables: a control panel
  (gain etc.), a squelcher (physical squelch control), a tape recorder that makes physical
  tapes to keep on shelves and replay later (audio only, never IQ).
- A small emitter-like plug-in on the receiver switches on a big circular screen around
  the player: 360 degree spectrum, a marker that can be grabbed and dragged, zoom.
- A long press on a controller button turns that screen off and on (not the Meta button).
- Two ways to play: seated at the desk tuning the receiver, or walking in the spectrum view.
