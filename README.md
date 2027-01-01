# vrsdr-server

The receiving half of **VRsdr**, a VR radio shack for the Meta Quest 2. It runs on the
computer the radio (SDR) is plugged into, does all the signal processing, and sends the
headset only sound and a picture of the spectrum.

The other half, the game itself, is **[vrsdr-game](https://github.com/barbless1/vrsdr-game)**, made with Godot. Below, "the app"
means that game.

```
SDR -> SDR++ Server -> (port 5259) -> vrsdr-server -> (Wi-Fi, port 5260) -> vrsdr-game
                                                   -> WAV file
```

- **[Quick start](#quick-start)**: hear a station in a few minutes
- [Install](#install) · [Windows](#windows) · [Run](#run) · [Radio controls](#radio-controls)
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

On Windows, follow [Windows](#windows) instead.

Replace 98000000 with an FM station near you, in **Hz** (98.0 MHz is 98000000). You should
hear it. If you do, stop terminal 3 with Ctrl+C and run
[vrsdr-game](https://github.com/barbless1/vrsdr-game) instead.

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
| Gain, AGC and sample rate from the app | Works; on a real radio, only the HackRF's `rf_gain` has been tried |
| RDS of FM stations: name, text, programme type, clock | Works, tried on real stations with a HackRF |
| Waterfall of the sound, computed by the server | Works; not yet measured on a Quest |
| Windows 10 and 11, 64-bit | All tests pass under Wine; not yet tried on real Windows, nor with a radio there |
| Search for the next station, for the scanner in the app | Works with simulated radios; not yet tried on a real one |
| Record to a 48 kHz mono WAV file | Works |
| Spectrum for the big screen: any part of it, from 10 kHz wide, always with 4096 points, and where the signals in it are | Works with simulated radios, also in the app; not yet tried with a real one nor in the headset |
| Choose the SDR from the app | Works with simulated radios; not yet tried with an RSP1 |

The automated tests use a real SDR++ Server with a simulated radio. The owner has also heard the radio and turned the tuning knob in VR, streamed from
an Arch Linux PC.

**Not verified yet:** the other radio controls on a physical radio, the server on Fedora, and anything
running on the Quest itself.

## Install

This part is for Linux. For Windows, see [below](#windows).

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

## Windows

For 64-bit Windows 10 or 11. SDR++ comes ready-made; only vrsdr-server has to be built, with
the free MSYS2 tools. Visual Studio is not supported.

### 1. The radio's driver

- **SDRplay RSP1:** install the SDRplay API for Windows (3.15) from
  [sdrplay.com/api](https://www.sdrplay.com/api/), then plug the radio in.
- **HackRF One:** plug it in and try it in SDR++ (step 2). If SDR++ does not list it, run
  [Zadig](https://zadig.akeo.ie/): **Options > List All Devices**, choose **HackRF One**, check
  that the USB ID is `1D50 6089`, choose **WinUSB** and click the install button. Be careful to
  choose the right device: Zadig replaces the driver of whatever is selected.

### 2. SDR++

1. Download `sdrpp_windows_x64.zip` from the
   [SDR++ releases](https://github.com/AlexandreRouma/SDRPlusPlus/releases) and extract it, for
   example so that you have `C:\sdrpp_windows_x64\sdrpp.exe`. It works with both radios.
2. Start `sdrpp.exe`, choose the radio under **Source**, press play, check that you receive a
   station, and close SDR++.

### 3. Build vrsdr-server

1. Install MSYS2 from [msys2.org](https://www.msys2.org/).
2. Open **MSYS2 UCRT64** from the Start menu. It must be that one: the other MSYS2 windows use
   other compilers.
3. Install the tools. If the first command closes the window, open it again and repeat it.

   ```bash
   pacman -Syu
   pacman -S --needed git mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,volk,fftw}
   ```

   The package is `volk`, not `vulkan-volk`, which is something else.
4. Go to this repository and build. `C:\Users\you\vrsdr-server` is written
   `/c/Users/you/vrsdr-server` here:

   ```bash
   cd /c/Users/you/vrsdr-server
   cmake -G Ninja -S . -B build
   cmake --build build
   ctest --test-dir build --output-on-failure
   cmake --install build --prefix dist
   ```

The new folder `dist` holds `vrsdr-server.exe` and the DLLs it needs. It works without MSYS2, and
you can copy the whole folder to another computer. Do not use the build folder of another
system: delete `build` first if you copied one along.

### 4. Run

Open two Command Prompt windows. SDR++ must be started **from its own folder**, or it does not
find its modules:

```bat
cd C:\sdrpp_windows_x64
sdrpp.exe --server --addr 127.0.0.1
```

```bat
cd C:\Users\you\vrsdr-server\dist
vrsdr-server.exe --freq 98000000 --mode fm --listen 5260
```

The first time, Windows asks whether vrsdr-server may use the network: allow it on **private
networks**, or the headset cannot connect. Your Wi-Fi must also be set to *Private* in the
Windows network settings. `ipconfig` shows the address to enter as `Host` in the app. Ctrl+C
stops each program.

To check the sound without the app, record ten seconds and open `test.wav`:

```bat
vrsdr-server.exe --freq 98000000 --mode fm --seconds 10 --out test.wav
```

All options are the same as on Linux ([Run](#run)); only write `vrsdr-server.exe` instead of
`./build/vrsdr-server`.

## Choose the radio once

SDR++ Server uses the radio last chosen in SDR++, with its gains and sample rate.

- **Radio on a computer with a screen:** open the normal SDR++ there, choose your radio
  under **Source**, press play, check that you receive a station, and close SDR++.
- **Radio on another computer:** run `sdrpp --server` there. In SDR++ on your own computer,
  choose the **SDR++ Server** source, enter the other computer's address and port 5259,
  and connect. Pick the radio in the remote source list, press play and check that you
  receive a station. Then stop, disconnect, and close SDR++ Server with Ctrl+C.

To change radio later, use the `source` control from the app (below), or stop both servers
and choose again. The project is used with two:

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
| `--fft-size N` | Points in a spectrum row, a power of two from 256 to 8192 | `4096` |
| `--fps R` | Spectrum rows per second, 1 to 60 | `20` |
| `--offset HZ` | How far below the station the radio is tuned | 100000, less at low sample rates and below 110 kHz |
| `--host HOST` | SDR++ Server address | `127.0.0.1` |
| `--port PORT` | SDR++ Server port (not the app's: that is `--listen`) | `5259` |

FM uses the 50 µs de-emphasis of Europe; the Americas use 75 µs, so stations there sound a
little bright. FM needs a sample rate of at least 250 kS/s: below that it is refused, and a
receiver already in FM goes back to AM.

In FM, the server also decodes **RDS**, the data many stations send about themselves. The
name usually takes a few seconds, the text longer, and the clock comes once a minute. It
needs a better signal than the sound does, and a bandwidth near the default: 50000 cuts it
off. What was received badly is left out, never guessed.

The gain matters most: a HackRF with `rf_gain` at 16 lost the RDS of stations that show it
within a second at 32. Being slightly off the station does not matter: FM has automatic
frequency control, up to 30 kHz.

### Search for stations

The app (or `--send seek=on`) can ask for the next station up the band. The server silences the
sound, looks at the band one window after the other, and tunes to the first station that
stands out of the noise; after the end of the band it goes on from the beginning.

| Mode | Where it looks |
|---|---|
| FM | 87.5 to 108 MHz, every 100 kHz |
| AM | The band around the present frequency: long, medium or a shortwave broadcast band, CB, aircraft (118 to 137 MHz) |
| USB, LSB | The amateur band around it |
| Outside all of these | 500 kHz on each side |

Once round the FM band takes about 4 s at 4 MS/s, twice that at 2 MS/s, and 45 s at 1 MS/s.
Too many false stations, or too few? Adjust the gains first. The thresholds are in `shapeOf`
in `src/seeker.cpp`.

### The spectrum for the big screen

The app says which part of the spectrum it wants to see, from 10 kHz to everything the radio
receives and beyond. The server always sends 4096 points for it, 20 times a second, so a narrower
part shows finer detail: 50 kHz has a point every 12 Hz. Places the radio does not receive are 0.

- **Where the radio is tuned:** where it receives as much of that part as it can, with the station
  safely inside. When nobody looks at the spectrum, 100 kHz below the station as always.
- **The line in the middle:** most radios show a strong signal of their own at the exact centre (a
  HackRF: 37 dB above the noise). The server takes it out of the picture.
- **Signals:** twice a second the server says where the signals are, for the mode in use, and how
  strong the noise is. The app's orb snaps to them, and its colours follow the noise.
- **Detail:** the screen in the app is 300 degrees wide, and a Quest 2 shows roughly 15 to 20
  pixels per degree. So 4096 points is about one per pixel; more would not be seen.
- **Wi-Fi:** sound and spectrum together take about 1.5 Mbit/s, half of it the sound. On a slow
  link, spectrum rows are dropped before any sound is. `--fps 10` or `--fft-size 2048` halves the
  spectrum's part.
- **The server's processor:** 2 % of one core at 2 MS/s, at most 15 % at 20 MS/s (measured on the
  development PC, not on the laptop).

### Check the stream without the app

`tools/listen.py` plays the sound through `aplay` (package `alsa-utils`), prints the
strongest signal once a second and each change of the RDS, lists the radio's controls, and can change settings:

```bash
python3 tools/listen.py --host SERVER_ADDRESS --send mode=fm --send frequency=98000000 \
    | aplay -f S16_LE -r 48000 -c 1
```

`--send` accepts `frequency`, `mode`, `bandwidth`, `squelch` (a level in dB, or `off`),
`spectrum` (`on` or `off`), `view` (`view=7100000,7300000`: the part of the spectrum to look at;
`off`: all of it), `seek` (`on`: tune to the next station up the band), and the [radio controls](#radio-controls), such as `rf_gain`.

## Radio controls

These names work whatever the radio, when it has the control:

| Name | SDRplay RSP1 | HackRF One |
|---|---|---|
| `rf_gain` | LNA gain, 4 positions | LNA gain, 0 to 40 dB in steps of 8 |
| `if_gain` | IF gain, shown as gain reduction, 59 to 20 dB | VGA gain, 0 to 62 dB in steps of 2 |
| `agc` | IF AGC; it locks the IF gain, not the LNA gain | none |
| `amp` | none | The RF amplifier: strong stations distort with it on |
| `source` | `SDRplay` in its list of options | `HackRF` in its list of options |
| `sample_rate`, `device` | Yes; the radio stops for a moment | Yes; the radio stops for a moment |
| `radio_bandwidth` | Yes | Yes |
| `if_mode` | Yes; the radio stops for a moment | none |

RTL-SDR radios have `rf_gain`, `agc` and `sample_rate`. Any other control of the radio can
be reached with its `id`, listed in `status.controls`. A knob turned to the right always
means more gain.

`source` is SDR++'s own list of radios. It holds every module SDR++ was built with, plugged
in or not. If the chosen one delivers nothing for 5 s, the server goes back to the one before
and says so. `sdrpp-git` on Arch has no SDRplay module: the RSP1 needs a build such as the
Fedora one above.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

| Test | What it checks |
|---|---|
| `receiver` | Audio of every mode from synthetic IQ, neighbouring stations, squelch, live changes |
| `rds` | RDS from bits and through FM: errors, noise, a radio whose clock or tuning is off, changing texts |
| `signals` | Where the signals in the spectrum are, in every mode: weak ones beside strong ones, none in noise, the radio's own line removed |
| `stream` | Spectrum rows, whole and zoomed; the app connection: slow, stalled, replaced, busy port |
| `seeker` | Finding stations on simulated bands: weak, close together, none at all, echoes of a strong one |
| `controls` | Reading the control lists of the SDRplay and the HackRF |
| `end_to_end` | (Linux only) The whole chain with a simulated radio: every command, reconnection, errors |

`end_to_end` needs `sdrpp` and Python 3 when CMake configures, no hardware, and does not
touch your SDR++ settings. The Godot scripts and their tests are in
[vrsdr-game](https://github.com/barbless1/vrsdr-game).

## Troubleshooting

**No sound in Godot?** Work down this list:

1. Does the server's terminal say `App connected from ...`? If not, compare `--listen` with
   `Port`, check `Host`, and check that `Open On Ready` is on.
2. Is the mode right? The server's default is AM; FM stations need `--mode fm`.
3. Distorted, or stations in several places? The radio is overloaded: lower the gains. On
   a HackRF, turn **Amp Enabled** off in SDR++ first.
4. Does `tools/listen.py` play the station? Then the problem is in the scene: is `Speaker`
   assigned, and are you near it? If not, check the station and gains in the desktop SDR++.

| Message or symptom | What to do |
|---|---|
| `Cannot connect to SDR++ Server` | Start `sdrpp --server`; check `--host` and `--port` |
| `already has a client` | Disconnect the desktop SDR++, or stop the other vrsdr-server |
| `No data from SDR++ Server (timed out)` | Is the radio plugged in (and, for SDRplay, the `sdrplay` service active)? Redo "Choose the radio once" |
| `Cannot listen on ...` | Another vrsdr-server is using that port |
| `--freq is in Hz` | 93 MHz is written 93000000 |
| `RSP1 does not answer` on the receiver | Is it plugged in (and the `sdrplay` service active)? |
| `RSP1 is not in SDR++` on the receiver | That SDR++ was built without its module (`sdrpp-git` on Arch has no SDRplay) |
| `This vrsdr-server cannot choose` on the receiver | Rebuild and restart vrsdr-server |
| `needs vrsdr-server protocol 5` in Godot | Update both this repository and [vrsdr-game](https://github.com/barbless1/vrsdr-game), then rebuild and restart the server |
| `is set by the AGC` | Turn the AGC off before changing that gain |
| Sound but no RDS | Turn `rf_gain` up (HackRF: 32) with `amp` off, and use the default bandwidth. A station that is noisy even then is too weak; not every station sends RDS |
| `sample rate is too low for fm` | Choose at least 250 kS/s |
| The Quest never connects | Use the computer's address, not `127.0.0.1`; on Fedora, `sudo firewall-cmd --add-port=5260/tcp`; on Windows, allow vrsdr-server on private networks in **Windows Security > Firewall > Allow an app**; check the Internet permission |
| The desktop SDR++ cannot reach the laptop | Start the server without `--addr 127.0.0.1`; `sudo firewall-cmd --add-port=5259/tcp`; some shared Wi-Fi also blocks this |
| SDRplay is missing from the source list | Linux: `systemctl status sdrplay`. Windows: install the SDRplay API |
| Windows: `libvolk.dll` or another DLL was not found | Start the program from the `dist` folder, not from `build` |
| Windows: SDR++ Server ends at once or has no sources | Start it from its own folder (`cd` first) |
| Windows: CMake does not find `volk` or `fftw3f` | Use the **MSYS2 UCRT64** window, and install the packages of step 3 |
| SDR++ Server crashes at startup | It does this when no source module loads; check the install |
| `libsdrpp_core.so: cannot open shared object file` | Add the `ld.so.conf.d` line of the Fedora install, then `sudo ldconfig` |

## Security

Neither SDR++ Server nor vrsdr-server has a password: whoever reaches port 5260 can listen
and change settings. Only use them on a network you trust.

## Roadmap

1. Receive, demodulate, record (done, 0.1.0)
2. Stream audio and spectrum, with a Godot client script (done, 0.2.0)
3. Control from the app (done, 0.3.0); FM, RDS and the choice of SDR (done, not yet released)
4. The big screen: live spectrum, zoom and signals (done, not yet released; the settings pages come next)
5. The Quest app: [vrsdr-game](https://github.com/barbless1/vrsdr-game)

## Licence

GPL-3.0, see [LICENSE](LICENSE). vrsdr-server compiles DSP code from
[SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) (GPL-3.0). It does not link the
SDRplay API.
