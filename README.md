# vrsdr-server

The receiving half of **VRsdr**, a VR radio shack for the Meta Quest 2. It runs on the
computer the radio (SDR) is plugged into, does all the signal processing, and sends the
headset only sound and a picture of the spectrum.

```
SDR -> SDR++ Server -> (port 5259) -> vrsdr-server -> (Wi-Fi, port 5260) -> Godot app
                                                   -> WAV file
```

- **[Quick start](#quick-start)**: hear a station in a few minutes
- [Install](#install) · [Run](#run) · [Use it from Godot](#use-it-from-godot)
- [Troubleshooting](#troubleshooting): no sound, no connection
- [INDEX.md](INDEX.md): map of the code, for changing it

## Quick start

You need SDR++ and vrsdr-server [installed](#install), and your radio
[chosen once](#choose-the-radio-once) in SDR++. Close the desktop SDR++, then:

```bash
sdrpp --server --addr 127.0.0.1                                  # terminal 1
./build/vrsdr-server --freq 98000000 --mode fm --listen 5260     # terminal 2
python3 tools/listen.py | aplay -f S16_LE -r 48000 -c 1          # terminal 3
```

Replace 98000000 with an FM station near you, in **Hz** (98.0 MHz is 98000000). You should
hear it. If you do, stop terminal 3 with Ctrl+C and run the Godot app instead.

Three things that are easy to get wrong:

- **The mode is AM unless you say otherwise.** An FM station needs `--mode fm`.
- **The port must match.** The Godot client uses 5260 unless you change it.
- **One app at a time.** The newest connection wins, so `listen.py` takes the sound away
  from Godot and the other way round. SDR++ Server also accepts a single client.

## What works

| Feature | State |
|---|---|
| AM, USB, LSB, and broadcast FM in mono | Works |
| Tuning, bandwidth, squelch and signal level | Works |
| Gain, AGC and sample rate from the app | Works with a simulated radio |
| Record to a 48 kHz mono WAV file | Works |
| Godot scripts: receiver client, and control panel for XR Tools | Works |
| Spectrum zoom | Not started |
| Choose the radio from the app | Not started |

The automated tests use a real SDR++ Server with a simulated radio, and Godot 4.8 without a
window. The owner has also heard the radio and turned the tuning knob in VR, streamed from
an Arch Linux PC.

**Not verified yet:** gain controls on a physical radio, the server on Fedora, and anything
running on the Quest itself.

## Install

### 1. SDR++

SDR++ provides the server that drives the radio. Use any recent build that includes the
module for your radio; `sdrpp-git` 1.0.4.r909 (`bad387c0`) on Arch passes the tests.

<details>
<summary><b>Fedora</b>: build SDR++ for the SDRplay RSP1 and the HackRF One</summary>

Only have a HackRF? Skip the SDRplay API and set `OPT_BUILD_SDRPLAY_SOURCE` to `OFF`.

SDRplay's licence allows its API only with genuine SDRplay hardware, and SDRplay tests the
API on Ubuntu LTS only.

```bash
sudo dnf install git cmake gcc-c++ make pkgconf-pkg-config fftw-devel volk-devel \
    libzstd-devel glfw-devel mesa-libGL-devel hackrf-devel
echo /usr/local/lib | sudo tee /etc/ld.so.conf.d/local.conf

# SDRplay API 3.15: download the Linux installer from https://www.sdrplay.com/api/
chmod +x SDRplay_RSP_API-Linux-3.15*.run
sudo ./SDRplay_RSP_API-Linux-3.15*.run
sudo ldconfig
systemctl status sdrplay          # should be active; then replug the radio

git clone https://github.com/AlexandreRouma/SDRPlusPlus.git
cd SDRPlusPlus
git checkout cd06c7d19214b6c5250d9d46c21d5294f8d89fa0
mkdir build && cd build
export LIBRARY_PATH=/usr/local/lib
cmake .. -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local \
    -DOPT_BUILD_SDRPLAY_SOURCE=ON -DOPT_BUILD_HACKRF_SOURCE=ON \
    -DOPT_BUILD_AIRSPY_SOURCE=OFF -DOPT_BUILD_AIRSPYHF_SOURCE=OFF \
    -DOPT_BUILD_PLUTOSDR_SOURCE=OFF \
    -DOPT_BUILD_RTL_SDR_SOURCE=OFF -DOPT_BUILD_AUDIO_SOURCE=OFF \
    -DOPT_BUILD_AUDIO_SINK=OFF
make -j$(nproc)
sudo make install
sudo ldconfig
```

</details>

### 2. vrsdr-server

The build needs CMake 3.20+, a C++17 compiler, git, pkg-config, VOLK and FFTW (single
precision).

```bash
# Arch; on Fedora, the packages of step 1 cover it
sudo pacman -S --needed base-devel cmake git libvolk fftw zstd glfw

cd vrsdr-server
cmake -S . -B build
cmake --build build -j
```

The first configure downloads SDR++ at a pinned commit; only its headers are used. To use
an existing copy, add `-DSDRPP_DIR=/path/to/SDRPlusPlus`.

### Choose the radio once

SDR++ Server uses the radio last chosen in SDR++, with its gains and sample rate.

- **Radio on a computer with a screen:** open the normal SDR++ there, choose your radio
  under **Source**, press play, check that you receive a station, and close SDR++.
- **Radio on another computer:** run `sdrpp --server` there. In SDR++ on your own computer,
  choose the **SDR++ Server** source, enter the other computer's address and port 5259,
  and connect. Pick the radio in the remote source list, press play and check that you
  receive a station. Then stop, disconnect, and close SDR++ Server with Ctrl+C.

To change radio later, stop both servers and choose again. The project is used with two:

| Radio | Mainly for | Example |
|---|---|---|
| SDRplay RSP1 | Shortwave | `--freq 9700000` (AM) |
| HackRF One | Everything else | `--freq 98000000 --mode fm` |

## Run

Start SDR++ Server first, then vrsdr-server:

```bash
sdrpp --server --addr 127.0.0.1      # only this computer can connect
./build/vrsdr-server --freq HZ [options]
```

| To do this | Options |
|---|---|
| Stream an FM station to the app | `--freq 98000000 --mode fm --listen 5260` |
| Stream a shortwave station to the app | `--freq 9700000 --listen 5260` |
| Record 30 seconds | `--freq 9700000 --seconds 30 --out station.wav` |

| Option | Meaning | Default |
|---|---|---|
| `--freq HZ` | Station at start, 10 kHz to 2 GHz (the carrier for USB and LSB); the app can change it | required |
| `--mode am\|usb\|lsb\|fm` | Demodulation | `am` |
| `--bandwidth HZ` | Channel width: AM 1000–15000, USB/LSB 500–12000, FM 50000–250000 | 10000 / 2800 / 150000 |
| `--listen PORT` | Stream to the app on this TCP port | off |
| `--bind ADDR` | Address to listen on for the app | `0.0.0.0` (every interface) |
| `--out FILE` | WAV file to write; the server stops when it is full, after about 12 hours | `vrsdr.wav`; with `--listen`, none |
| `--seconds S` | Stop after this much audio | until Ctrl+C |
| `--fft-size N` | Spectrum bins, a power of two from 256 to 8192 | `2048` |
| `--fps R` | Spectrum rows per second, 1 to 60 | `20` |
| `--offset HZ` | How far below the station the radio is tuned | 100000, less at low sample rates and below 110 kHz |
| `--host HOST` | SDR++ Server address | `127.0.0.1` |
| `--port PORT` | SDR++ Server port (not the app's: that is `--listen`) | `5259` |

FM uses the 50 µs de-emphasis of Europe; the Americas use 75 µs, so stations there sound a
little bright. FM needs a sample rate of at least 250 kS/s: below that it is refused, and a
receiver already in FM goes back to AM.

### Check the stream without the app

`tools/listen.py` plays the sound through `aplay` (package `alsa-utils`), prints the
strongest signal once a second, lists the radio's controls, and can change settings:

```bash
python3 tools/listen.py --host SERVER_ADDRESS --send mode=fm --send frequency=98000000 \
    | aplay -f S16_LE -r 48000 -c 1
```

`--send` accepts `frequency`, `mode`, `bandwidth`, `squelch` (a level in dB, or `off`),
`spectrum` (`on` or `off`), and the [radio controls](#radio-controls), such as `rf_gain`.

## Use it from Godot

1. Copy `godot/vrsdr_client.gd` into the Godot project.
2. Add a `Node` and attach the script.
3. Add an `AudioStreamPlayer3D` where the sound should come from.
4. Click the node of step 2 and set, in the Inspector:

| Property | Set it to |
|---|---|
| `Host` | `127.0.0.1` when Godot runs on the server's computer; for the Quest, the address of that computer (`ip addr` shows it) |
| `Port` | The number given to `--listen` |
| `Speaker` | The `AudioStreamPlayer3D` |
| `Open On Ready` | On, or nothing connects until a script calls `open()` |

For the Quest, also enable the **Internet** permission in the Android export preset.

After updating vrsdr-server, copy the scripts again: both sides must speak the same
protocol.

With the client node named `VRsdrClient`, a script on its parent can use it like this:

```gdscript
extends Node3D

@onready var radio: VRsdrClient = $VRsdrClient

func _ready() -> void:
	radio.status_changed.connect(func(status): print("Station ", status.station_hz, " Hz"))
	radio.spectrum_received.connect(_on_spectrum_row)

func _on_spectrum_row(row: PackedByteArray) -> void:
	pass  # one byte per bin, lowest frequency first
```

| Signal | When |
|---|---|
| `connected`, `disconnected` | The link comes and goes; the client retries by itself |
| `status_changed(status)` | On connect and after any change: every setting and radio control |
| `level_changed(db, open)` | Signal level and squelch state, about 10 times a second |
| `command_refused(reason)` | A change was not accepted |
| `spectrum_received(row)` | About 20 times a second |
| `audio_received(pcm)` | 16-bit mono at 48 kHz, for example to record a tape |

| Call | Effect |
|---|---|
| `set_frequency(hz)`, `tune_by(delta_hz)` | Tune |
| `set_mode("am" \| "usb" \| "lsb" \| "fm")` | Demodulation |
| `set_bandwidth(hz)` | Channel width, 0 for the default |
| `set_squelch(db)`, `set_squelch(null)` | Squelch threshold, or off |
| `set_spectrum_enabled(false)` | Stop the spectrum while the big screen is off |
| `set_control(name, value)` | A radio control: number, option index or `true`/`false` |
| `set_control_position(name, 0..1)` | The same from a knob position |
| `get_control(name)`, `get_control_position(name)` | Read a control back |

Calls can be made every frame: the client sends the latest values 20 times a second. It
keeps at most about 0.3 s of sound waiting, and reconnects after 6 s without any data. For
the volume, use the player's `volume_db`; the server is not involved.

### Radio controls

These names work whatever the radio, when it has the control:

| Name | SDRplay RSP1 | HackRF One |
|---|---|---|
| `rf_gain` | LNA gain, 4 positions | LNA gain, 0 to 40 dB in steps of 8 |
| `if_gain` | IF gain, shown as gain reduction, 59 to 20 dB | VGA gain, 0 to 62 dB in steps of 2 |
| `agc` | IF AGC; it locks the IF gain, not the LNA gain | none |
| `sample_rate`, `device` | Yes; the radio stops for a moment | Yes; the radio stops for a moment |
| `radio_bandwidth` | Yes | Yes |
| `if_mode` | Yes; the radio stops for a moment | none |

RTL-SDR radios have `rf_gain`, `agc` and `sample_rate`. Any other control of the radio can
be reached with its `id`, listed in `status.controls`. A knob turned to the right always
means more gain.

### Control panel with Godot XR Tools

`godot/control_panel.gd` connects XR Tools knobs and buttons to the client.

1. Copy it next to `vrsdr_client.gd`, with the XR Tools plugin enabled.
2. Put it on the panel's root node and assign `Radio` in the Inspector (required).
3. Assign the knobs and buttons you have; leave the others empty.

| Property | Node | What it does |
|---|---|---|
| `Tuning Knob` | hinge | Turns without end: 100 Hz per degree, 10 kHz in FM (both adjustable) |
| `Rf Gain Knob`, `If Gain Knob` | hinge | The gains above; the hinge limits set how far the knob turns |
| `Squelch Knob` | hinge | Off at its left end |
| `Agc Button` | area button | AGC on or off |
| `Mode Button` | area button | AM, USB, LSB, FM, AM... |

After a refused change, a knob goes back to the real value once you let go of it.

A hinge (`interactable_hinge.gd`) turns around its own X axis and always sits at its
parent's origin, so place its parent, not the hinge. To be grabbed, a knob needs a handle:

```
KnobPivot (Node3D)              place and turn this one
└── Knob (hinge)                assign this one to the panel
    ├── MeshInstance3D          what you see
    └── HandleOrigin (Node3D)   beside the axis, for example 6 cm away
        └── InteractableHandle  XR Tools' interactable_handle.tscn
            └── CollisionShape3D
```

An area button (`interactable_area_button.gd`) needs a mesh assigned to `Button`, a
collision shape, and something on the player's hand to press it, such as XR Tools'
`poke.tscn`.

Avoid materials with **Refraction** (such as the crystal materials of the Terrain3D demo)
on anything seen in VR: they can look different in each eye, and they are slow on a Quest.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

| Test | What it checks |
|---|---|
| `receiver` | Audio of every mode from synthetic IQ, neighbouring stations, squelch, live changes |
| `stream` | Spectrum rows; the app connection: stalled, replaced, busy port |
| `controls` | Reading the control lists of the SDRplay and the HackRF |
| `end_to_end` | The whole chain with a simulated radio: every command, reconnection, errors |

`end_to_end` needs `sdrpp` and Python 3 when CMake configures, no hardware, and does not
touch your SDR++ settings. Its Godot steps only run if `godot` or `godot4` is on the PATH
when CMake configures; otherwise run it by hand:

```bash
python3 tests/e2e_test.py build/vrsdr-server --godot /path/to/Godot_v4.8
```

`control_panel.gd` has no test here, because it needs XR Tools.

## Troubleshooting

**No sound in Godot?** Work down this list:

1. Does the server's terminal say `App connected from ...`? If not, compare `--listen` with
   `Port`, check `Host`, and check that `Open On Ready` is on.
2. Is the mode right? The server's default is AM; FM stations need `--mode fm`.
3. Does `tools/listen.py` play the station? Then the problem is in the scene: is `Speaker`
   assigned, and are you near it? If not, check the station and gains in the desktop SDR++.

| Message or symptom | What to do |
|---|---|
| `Cannot connect to SDR++ Server` | Start `sdrpp --server`; check `--host` and `--port` |
| `already has a client` | Disconnect the desktop SDR++, or stop the other vrsdr-server |
| `No data from SDR++ Server (timed out)` | Is the radio plugged in (and, for SDRplay, the `sdrplay` service active)? Redo "Choose the radio once" |
| `Cannot listen on ...` | Another vrsdr-server is using that port |
| `--freq is in Hz` | 93 MHz is written 93000000 |
| `needs vrsdr-server protocol 2` in Godot | Update the server and copy the Godot scripts again |
| `is set by the AGC` | Turn the AGC off before changing that gain |
| `sample rate is too low for fm` | Choose at least 250 kS/s |
| The Quest never connects | Use the computer's address, not `127.0.0.1`; on Fedora, `sudo firewall-cmd --add-port=5260/tcp`; check the Internet permission |
| The desktop SDR++ cannot reach the laptop | Start the server without `--addr 127.0.0.1`; `sudo firewall-cmd --add-port=5259/tcp`; some shared Wi-Fi also blocks this |
| SDRplay is missing from the source list | `systemctl status sdrplay` |
| SDR++ Server crashes at startup | It does this when no source module loads; check the install |
| `libsdrpp_core.so: cannot open shared object file` | Add the `ld.so.conf.d` line of the Fedora install, then `sudo ldconfig` |

## Security

Neither SDR++ Server nor vrsdr-server has a password: whoever reaches port 5260 can listen
and change settings. Only use them on a network you trust.

## Roadmap

1. Receive, demodulate, record (done, 0.1.0)
2. Stream audio and spectrum, with a Godot client script (done, 0.2.0)
3. Control from the app (done, 0.3.0); FM (done, not yet released)
4. Spectrum zoom for the big screen
5. The Quest app, built with Godot (separate project)

## Licence

GPL-3.0, see [LICENSE](LICENSE). vrsdr-server compiles DSP code from
[SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) (GPL-3.0). It does not link the
SDRplay API.
