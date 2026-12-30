# vrsdr-server

The receiving half of **VRsdr**, a Meta Quest 2 app for shortwave listening. It runs on
the computer the SDR is plugged into, next to SDR++ Server, and does the signal
processing so that the headset does not have to.

A file-by-file map of the code is in [INDEX.md](INDEX.md).

## Status: 0.3.0

| Feature | State |
|---|---|
| Connect to SDR++ Server and tune | Works |
| Demodulate AM, USB and LSB | Works |
| Record to a 48 kHz mono WAV file | Works |
| Stream audio and spectrum to the app | Works |
| Change frequency, mode and bandwidth from the app | Works |
| Gain, AGC and sample rate from the app | Works |
| Squelch and signal level | Works |
| Godot scripts for the app and its control panel | Works |
| Spectrum zoom | Not started |
| Choose the radio from the app | Not started (choose it once, see below) |

Tested on Ubuntu 24.04 against a real SDR++ Server with a simulated radio, with the
client running in Godot 4.8 without a window. Also checked by hand: SDR++'s SDRplay
module against a stand-in for the SDRplay library, and the control panel script with
XR Tools 4.5.2 knobs and buttons. **Not yet tested on Fedora, with a physical SDR, on a
Quest or over real Wi-Fi.**

## How it fits together

```
SDR -> SDR++ Server -> (localhost:5259) -> vrsdr-server -> (Wi-Fi:5260) -> Godot app
                                                        -> WAV file
```

SDR++ Server drives the radio and sends raw IQ. vrsdr-server tunes it, then filters and
demodulates the signal with SDR++'s DSP code, and passes the app's gain changes on. The raw IQ never leaves the machine: the
app receives only audio and spectrum rows, about 1.1 Mbit/s with the default settings.

## 1. Install SDR++ Server

These commands are for Fedora with an SDRplay RSP1. SDRplay's licence allows its API
only with genuine SDRplay hardware, and SDRplay tests the API on Ubuntu LTS only.

```bash
sudo dnf install git cmake gcc-c++ make pkgconf-pkg-config fftw-devel volk-devel \
    libzstd-devel glfw-devel mesa-libGL-devel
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
    -DOPT_BUILD_SDRPLAY_SOURCE=ON \
    -DOPT_BUILD_AIRSPY_SOURCE=OFF -DOPT_BUILD_AIRSPYHF_SOURCE=OFF \
    -DOPT_BUILD_HACKRF_SOURCE=OFF -DOPT_BUILD_PLUTOSDR_SOURCE=OFF \
    -DOPT_BUILD_RTL_SDR_SOURCE=OFF -DOPT_BUILD_AUDIO_SOURCE=OFF \
    -DOPT_BUILD_AUDIO_SINK=OFF
make -j$(nproc)
sudo make install
sudo ldconfig
```

### Choose the radio once

vrsdr-server does not pick the radio yet. SDR++ Server remembers the choice (and the
gains), so make it once:

1. On the laptop, run `sdrpp --server`.
2. In a desktop SDR++ on another computer, choose the **SDR++ Server** source, enter the
   laptop's address and port 5259, and connect.
3. Pick **SDRplay** in the remote source list, press play and check that you receive a
   station.
4. Stop, disconnect, and close SDR++ Server with Ctrl+C.

## 2. Build vrsdr-server

```bash
cd vrsdr-server
cmake -S . -B build
cmake --build build -j
```

The first configure downloads SDR++ at the pinned commit; only its headers are used. To
reuse the clone from step 1 instead, add `-DSDRPP_DIR=/path/to/SDRPlusPlus`.

Requirements: CMake 3.20+, a C++17 compiler, git, pkg-config, VOLK and FFTW (single
precision). The packages from step 1 cover all of them.

## 3. Run

```bash
sdrpp --server --addr 127.0.0.1                        # terminal 1: local access only

./build/vrsdr-server --freq 9700000 --listen 5260      # terminal 2: stream to the app
```

Replace 9700000 with the frequency, in Hz, of a station you can receive. To record a file
instead, use `--seconds 30 --out station.wav` in place of `--listen 5260`.

| Option | Meaning | Default |
|---|---|---|
| `--freq HZ` | Station at start (the carrier for USB and LSB); the app can change it | required |
| `--mode am\|usb\|lsb` | Demodulation | `am` |
| `--bandwidth HZ` | Channel width: AM 1000–15000, USB/LSB 500–12000 | 10000 / 2800 |
| `--offset HZ` | How far below the station the radio is tuned | 100000, or a quarter of the sample rate if smaller |
| `--listen PORT` | Stream to the app on this TCP port | off |
| `--bind ADDR` | Address to listen on for the app | `0.0.0.0` (every interface) |
| `--fft-size N` | Spectrum bins, a power of two from 256 to 8192 | `2048` |
| `--fps R` | Spectrum rows per second, 1 to 60 | `20` |
| `--seconds S` | Stop after this much audio | until Ctrl+C |
| `--out FILE` | WAV file to write (holds about 12 hours) | `vrsdr.wav`; with `--listen`, none |
| `--host HOST` | SDR++ Server address | `127.0.0.1` |
| `--port PORT` | SDR++ Server port | `5259` |

One app is served at a time, and the newest connection wins, so a headset that went to
sleep cannot block its own return.

### Check the stream without the app

On another computer with `aplay` (package `alsa-utils`):

```bash
python3 tools/listen.py --host LAPTOP_ADDRESS | aplay -f S16_LE -r 48000 -c 1
```

You should hear the station and see the strongest signal printed once a second. The
radio's controls are listed when it connects, and `--send` changes settings:

```bash
python3 tools/listen.py --host LAPTOP_ADDRESS \
    --send frequency=9700000 --send squelch=-60 --send rf_gain=1 | aplay -f S16_LE -r 48000 -c 1
```

The names are `frequency`, `mode`, `bandwidth`, `squelch` (a level or `off`), `spectrum`
(`on` or `off`), or a radio control such as `rf_gain`, `if_gain`, `agc` or `sample_rate`.

## 4. Use it from Godot

1. Copy `godot/vrsdr_client.gd` into the Godot project.
2. Add a `Node`, attach the script, and set `host` to the laptop's address.
3. Add an `AudioStreamPlayer3D` and assign it to `speaker`.
4. In the Android export preset, enable the **Internet** permission.

The script and the server must speak the same protocol: after updating vrsdr-server,
copy the scripts into the Godot project again.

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

The client plays the audio itself and keeps at most about 0.3 s waiting: after a network
stall it skips ahead.

### Change settings

| Call | Effect |
|---|---|
| `set_frequency(hz)`, `tune_by(delta_hz)` | Tune |
| `set_mode("am" \| "usb" \| "lsb")` | Demodulation |
| `set_bandwidth(hz)` | Channel width, 0 for the default |
| `set_squelch(db)`, `set_squelch(null)` | Squelch threshold, or off |
| `set_spectrum_enabled(false)` | Stop the spectrum while the big screen is off |
| `set_control(name, value)` | A radio control: number, option index or `true`/`false` |
| `set_control_position(name, 0..1)` | The same from a knob position |
| `get_control(name)`, `get_control_position(name)` | Read a control back |

Calls can be made every frame: the client sends the latest values 20 times a second. To
change the speaker volume, use the player's `volume_db`; the server is not involved.

### Radio controls on the RSP1

| Name | What it is | Note |
|---|---|---|
| `rf_gain` | LNA gain | 4 positions |
| `if_gain` | IF gain | Shown as gain reduction, 59 to 20 dB |
| `agc` | IF AGC | Locks the IF gain; the LNA gain stays free |
| `sample_rate`, `radio_bandwidth`, `if_mode`, `device` | As in SDR++ | The radio stops for a moment |

A knob turned to the right always means more gain.

### Control panel with Godot XR Tools

`godot/control_panel.gd` connects knobs and buttons to the client:

1. Copy it into the project next to `vrsdr_client.gd`, with the XR Tools plugin enabled.
2. Make each knob from XR Tools' `interactable_hinge.tscn` and each button from
   `interactable_area_button.tscn`. The knobs' limits set how far they turn.
3. Put the script on the panel's root node and assign `radio`, the knobs and the buttons
   in the inspector. Leave out what you don't have.

The tuning knob turns without end (100 Hz per degree). The squelch knob is off at its
left end. Knobs move back to the real value after a refused change, but never while held.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

- `receiver`: synthetic IQ at 2 MS/s through the DSP chain. Checks AM, USB and LSB
  audio, rejection of the other sideband and of a neighbouring station, uneven block
  sizes and invalid settings.
- `stream`: spectrum rows from synthetic IQ (peak position and level), and the app
  connection: a stalled app, a replaced app, a busy port, commands.
- `controls`: reading SDR++'s control list, built by hand after the SDRplay menu.
- `end_to_end`: a simulated radio (a fake `rtl_tcp` server) feeds a real SDR++ Server,
  and vrsdr-server records and streams from it. Checks tuning, audio, spectrum, every
  command from the app, reconnection, Ctrl+C and the error messages. It needs `sdrpp` installed and
  Python 3, uses a temporary SDR++ configuration and needs no hardware. If `godot` is on
  the PATH when you configure, it also runs the client script in Godot.

## Troubleshooting

| Symptom | What to do |
|---|---|
| `Cannot connect to SDR++ Server` | Start `sdrpp --server`; check `--host` and `--port` |
| `already has a client` | Disconnect the desktop SDR++ first |
| `Cannot listen on ...` | Another vrsdr-server is using that port |
| `needs vrsdr-server protocol 2` in Godot | Update the server and copy the Godot scripts again |
| `is set by the AGC` | Turn the AGC off before changing that gain |
| The app never connects | Use the laptop's network address, not `127.0.0.1`; `sudo firewall-cmd --add-port=5260/tcp`; check the Internet permission |
| `No data from SDR++ Server (timed out)` | Check the radio is plugged in and `sdrplay` is active, then redo "Choose the radio once" |
| SDRplay is missing from the source list | `systemctl status sdrplay` |
| SDR++ Server crashes at startup | It does this when no source module loads; check the install |
| `libsdrpp_core.so: cannot open shared object file` | Add the `ld.so.conf.d` line above, then `sudo ldconfig` |
| The desktop SDR++ cannot reach the laptop | `sudo firewall-cmd --add-port=5259/tcp`; some shared Wi-Fi also blocks this |

Neither SDR++ Server nor vrsdr-server has a password: whoever reaches port 5260 can
listen and change settings. Only use them on a network you trust.

## Roadmap

1. Receive, demodulate, record (done, 0.1.0)
2. Stream audio and spectrum, with a Godot client script (done, 0.2.0)
3. Control from the app: frequency, mode, bandwidth, squelch, gain, spectrum on/off
   (done, 0.3.0)
4. Spectrum zoom for the big screen
5. The Quest app, built with Godot (separate project)

## Licence

GPL-3.0, see [LICENSE](LICENSE). vrsdr-server compiles DSP code from
[SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) (GPL-3.0). It does not link the
SDRplay API.
