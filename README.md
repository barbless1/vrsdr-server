# vrsdr-server

The receiving half of **VRsdr**, a Meta Quest 2 app for shortwave listening. It runs on
the computer the SDR is plugged into, next to SDR++ Server, and does the signal
processing so that the headset does not have to.

A file-by-file map of the code is in [INDEX.md](INDEX.md).

## Status: 0.1.0

| Feature | State |
|---|---|
| Connect to SDR++ Server and tune | Works |
| Demodulate AM, USB and LSB | Works |
| Record to a 48 kHz mono WAV file | Works |
| Send audio and spectrum to the headset | Not started |
| Change frequency or mode while running | Not started |
| Gain control | Not started (set it once in SDR++, see below) |
| Squelch | Not started |

Tested on Ubuntu 24.04 against a real SDR++ Server fed by a simulated radio.
**Not yet tested on Fedora or with a physical SDR.**

## How it fits together

```
SDR -> SDR++ Server -> (localhost:5259) -> vrsdr-server -> WAV file
                                                           (later: Wi-Fi -> Quest)
```

SDR++ Server drives the radio and sends raw IQ. vrsdr-server tunes it, then filters and
demodulates the signal with SDR++'s DSP code. The raw IQ never leaves the machine.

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

vrsdr-server does not pick the radio or set the gain yet. SDR++ Server remembers both,
so set them once:

1. On the laptop, run `sdrpp --server`.
2. In a desktop SDR++ on another computer, choose the **SDR++ Server** source, enter the
   laptop's address and port 5259, and connect.
3. Pick **SDRplay** in the remote source list, set sample rate and gains, press play and
   check that you receive a station.
4. Stop, disconnect, and close SDR++ Server with Ctrl+C.

## 2. Build vrsdr-server

```bash
cd vrsdr-server
cmake -S . -B build
cmake --build build -j
```

The first configure downloads SDR++ at the pinned commit; only its headers are used. To
reuse the clone from step 1 instead, add `-DSDRPP_DIR=/path/to/SDRPlusPlus`.

Requirements: CMake 3.20+, a C++17 compiler, git, pkg-config and VOLK.

## 3. Run

```bash
sdrpp --server --addr 127.0.0.1      # terminal 1: only this machine can connect

./build/vrsdr-server --freq 9700000 --seconds 30 --out station.wav     # terminal 2
```

Replace 9700000 with the frequency, in Hz, of a station you can receive.

| Option | Meaning | Default |
|---|---|---|
| `--freq HZ` | Station frequency (the carrier for USB and LSB) | required |
| `--mode am\|usb\|lsb` | Demodulation | `am` |
| `--bandwidth HZ` | Channel width: AM 1000–15000, USB/LSB 500–12000 | 10000 / 2800 |
| `--offset HZ` | How far below the station the radio is tuned | 100000, or a quarter of the sample rate if smaller |
| `--seconds S` | Length of the recording | until Ctrl+C |
| `--out FILE` | WAV file to write (holds about 12 hours) | `vrsdr.wav` |
| `--host HOST` | SDR++ Server address | `127.0.0.1` |
| `--port PORT` | SDR++ Server port | `5259` |

## Tests

```bash
ctest --test-dir build --output-on-failure
```

- `receiver`: synthetic IQ at 2 MS/s through the DSP chain. Checks AM, USB and LSB
  audio, rejection of the other sideband and of a neighbouring station, uneven block
  sizes and invalid settings.
- `end_to_end`: a simulated radio (a fake `rtl_tcp` server) feeds a real SDR++ Server,
  and vrsdr-server records from it. Checks tuning, audio, reconnection, Ctrl+C and the
  error messages. It needs `sdrpp` installed and Python 3, uses a temporary SDR++
  configuration and needs no hardware.

## Troubleshooting

| Symptom | What to do |
|---|---|
| `Cannot connect to SDR++ Server` | Start `sdrpp --server`; check `--host` and `--port` |
| `already has a client` | Disconnect the desktop SDR++ first |
| `No data from SDR++ Server (timed out)` | Check the radio is plugged in and `sdrplay` is active, then redo "Choose the radio once" |
| SDRplay is missing from the source list | `systemctl status sdrplay` |
| SDR++ Server crashes at startup | It does this when no source module loads; check the install |
| `libsdrpp_core.so: cannot open shared object file` | Add the `ld.so.conf.d` line above, then `sudo ldconfig` |
| The desktop SDR++ cannot reach the laptop | `sudo firewall-cmd --add-port=5259/tcp`; some shared Wi-Fi also blocks this |

SDR++ Server has no password. Only let other machines reach it on a network you trust.

## Roadmap

1. Receive, demodulate, record (done, 0.1.0)
2. Stream audio and spectrum over the network, with a Python test client
3. Control while running: frequency, mode, bandwidth, squelch, gain
4. The Quest app, built with Godot (separate project)

## Licence

GPL-3.0, see [LICENSE](LICENSE). vrsdr-server compiles DSP code from
[SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) (GPL-3.0). It does not link the
SDRplay API.
