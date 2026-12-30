# VRsdr

A VR radio shack for Meta Quest 2: listen to radio and walk through the spectrum.
This repository is `vrsdr-server`, the receiving half, plus the Godot scripts that talk to it.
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
- The owner commits and pushes: never do either, only change the files.
- Update `README.md` and `INDEX.md` with every change.
- A change to the message format raises the protocol version on both sides.
- Finish a step with: what now works, the commands to verify it, pass criteria, real traps.

## State at version 0.3.0

Works: AM, USB, LSB, FM (mono, added after 0.3.0); tuning; bandwidth; squelch and level; LNA gain, IF gain, IF AGC and
sample rate; spectrum on/off; WAV recording; `godot/vrsdr_client.gd` and
`godot/control_panel.gd` (XR Tools knobs and buttons).

The owner has heard the radio in Godot and turned the tuning knob by hand in VR, streamed
from the Arch PC to the headset (WiVRn): the frequency follows the knob, and a knob held still stays put.
The tests use a simulated radio and headless
Godot; `control_panel.gd` has no test in this repository (it needs XR Tools). Not yet
verified: gain controls on a physical radio (RSP1 or HackRF), the app running on the Quest
itself, and the server on Fedora. `vrsdr_client.gd` creates new arrays for incoming audio; its cost on the Quest
has not been measured.

## Next task: try FM and the gains on a real radio

Mode `fm` and the HackRF gain names are tested with simulated data only. Listen to an FM
station (`--mode fm`), check the level, then turn `rf_gain` and `if_gain`.

- Details and the reasons for the numbers: `INDEX.md`, "Receiver chain".
- `control_panel.gd` has FM on the mode button and 10 kHz per degree in FM. The owner's
  scene only has the tuning knob so far: gain and squelch knobs and buttons are to be built.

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
