# VRsdr

A VR radio shack for Meta Quest 2: listen to radio and walk through the spectrum.
This repository is `vrsdr-server`, the receiving half, plus the Godot scripts that talk to it.
Read `INDEX.md` (code map, protocol) and `README.md` (install, run) before changing code.

## Setup of the machines

- Development: Arch Linux, Godot 4.8 (the Godot app is a separate project, not in this repo).
- Radio: a Fedora laptop with an SDRplay RSP1, running SDR++ Server and vrsdr-server.
- Target headset: Meta Quest 2 (standalone `.apk`).

## Architecture (as built)

    RSP1 -> SDR++ Server -> localhost:5259 -> vrsdr-server -> Wi-Fi:5260 -> Godot (GDScript)

- All DSP runs on the laptop. The headset gets 48 kHz audio and spectrum rows.
- This replaced the first plan (a C++ GDExtension on the headset linking SDR++). Where an
  older spec still says GDExtension, follow this file unless the owner decides otherwise.
- SDR++ is used for its DSP headers only, pinned by `SDRPP_COMMIT` in `CMakeLists.txt`.
  After configuring, its sources are in `build/_deps/sdrpp-src`.

## Build and test

    sudo pacman -S --needed base-devel cmake git libvolk fftw zstd glfw
    cmake -S . -B build && cmake --build build -j
    ctest --test-dir build --output-on-failure

- `end_to_end` exists only if `sdrpp` and `python3` are found when CMake configures;
  its Godot steps need `godot` or `godot4` on the PATH. If a test or step was skipped, say
  so instead of reporting that everything passed.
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
- Update `README.md` and `INDEX.md` with every change.
- A change to the message format raises the protocol version on both sides.
- Finish a step with: what now works, the commands to verify it, pass criteria, real traps.

## State at version 0.3.0

Works: AM, USB, LSB; tuning; bandwidth; squelch and level; LNA gain, IF gain, IF AGC and
sample rate; spectrum on/off; WAV recording; `godot/vrsdr_client.gd` and
`godot/control_panel.gd` (XR Tools knobs and buttons).

The owner has heard the radio in the Godot simulation. Tests were written against a
simulated radio on Ubuntu, with headless Godot. Not yet verified: the 0.3.0 gain controls
on the physical RSP1, knobs used by hand in VR, anything on a Quest, and the Arch package
line above. `vrsdr_client.gd` creates new arrays for incoming audio; its cost on the Quest
has not been measured.

## Next task: broadcast FM

Add mode `fm` (wide FM, mono first) so FM stations can be heard. No code written yet.

- Reference: `decoder_modules/radio/src/demodulators/wfm.h` in SDR++: IF rate 250 kHz,
  bandwidth 150 kHz (50 to 250 kHz), deviation = bandwidth / 2, de-emphasis 50 us.
- Discriminator: `core/src/dsp/demod/quadrature.h`.
- Trap: the audio resampler in `src/receiver.cpp` assumes upsampling (low-pass cutoff =
  IF rate / 2). Going from 250 kHz down to 48 kHz it must cut below 24 kHz (about 15 kHz
  for mono), or the audio aliases.
- AM and SSB rely on the demodulator's AGC and FM has none: check the FM level against
  `OUTPUT_GAIN` in `main.cpp`.
- Places to change: `INDEX.md`, "Where to change things".
- Tests: add a synthetic FM signal to `tests/test_receiver.cpp` (it only makes AM and
  carriers today) and check the mode switch end to end.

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
