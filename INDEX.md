# Codebase index

Version 0.2.0. Update this file and the README with every change.

```
vrsdr-server/
├── CMakeLists.txt          build, SDR++ pin, tests
├── README.md               what it is, install, run, use from Godot
├── INDEX.md                this file
├── LICENSE                 GPL-3.0
├── .gitignore
├── src/
│   ├── main.cpp            command line and main loop
│   ├── protocol.h          SDR++ Server wire format (input)
│   ├── sdrpp_client.h      SDR++ Server connection
│   ├── sdrpp_client.cpp
│   ├── receiver.h          IQ to audio
│   ├── receiver.cpp
│   ├── spectrum.h          IQ to spectrum rows
│   ├── spectrum.cpp
│   ├── stream_protocol.h   app wire format (output)
│   ├── stream_server.h     app connection
│   ├── stream_server.cpp
│   ├── wav_writer.h        WAV output
│   └── wav_writer.cpp
├── godot/
│   └── vrsdr_client.gd     receives the stream in the Godot app
├── tools/
│   └── listen.py           receives the stream in a terminal
└── tests/
    ├── test_receiver.cpp   audio from synthetic signals
    ├── test_stream.cpp     spectrum rows and the app connection
    ├── e2e_test.py         whole chain with a simulated radio
    └── godot_client_test.gd  the client script inside headless Godot
```

## Files

| File | Responsibility | Main symbols |
|---|---|---|
| `src/main.cpp` | Options, session, Ctrl+C | `Options`, `parse`, `run`, `handleControl`, `OUTPUT_GAIN` |
| `src/protocol.h` | SDR++ packet types, command ids, sample types | namespace `vrsdr::proto` |
| `src/sdrpp_client.*` | TCP connection to SDR++, framing, commands, IQ decoding | `SdrppClient`, `Packet`, `decodeBaseband` |
| `src/receiver.*` | Channel filter, demodulator, resampling to 48 kHz | `Receiver`, `ReceiverSettings`, `Mode`, `modeInfo` |
| `src/spectrum.*` | Windowed FFT, dB, one byte per bin | `Spectrum` |
| `src/stream_protocol.h` | Message types and status fields sent to the app | namespace `vrsdr::stream` |
| `src/stream_server.*` | Non-blocking TCP server for one app | `StreamServer` |
| `src/wav_writer.*` | 16-bit mono WAV, header completed on close | `WavWriter` |
| `godot/vrsdr_client.gd` | Connects, reconnects, parses, plays audio | `VRsdrClient` |
| `tools/listen.py` | Terminal client, also used by the end-to-end test | `read_message`, `parse_status`, `peak` |
| `tests/test_receiver.cpp` | Tone and rejection checks on `Receiver` | `synthesize`, `demodulate`, `expectTone` |
| `tests/test_stream.cpp` | Checks on `Spectrum` and `StreamServer` | `testSpectrum`, `testServer` |
| `tests/e2e_test.py` | Fake `rtl_tcp` radio plus a real SDR++ Server | `FakeRadio`, `check_streaming`, `check_godot` |

The `vrsdr_core` library holds everything in `src/` except `main.cpp`, so tests can
link it.

## Data flow

1. `run` opens the app port (with `--listen`), creates an `SdrppClient` and waits for
   SDR++ Server to announce its sample rate.
2. It sends: 16-bit samples, compression off, frequency (`--freq` minus `--offset`),
   start.
3. Each turn of the loop, `StreamServer::service` accepts a new app and sends what is
   pending. A new app gets the status first.
4. For each baseband packet: `decodeBaseband` -> `Receiver::process` -> multiply by
   `OUTPUT_GAIN` (0.5) -> `WavWriter::write` and `StreamServer::sendAudio`. The same IQ
   goes to `Spectrum::process` -> `StreamServer::sendSpectrum`. Both stream steps run only
   while an app is connected.
5. On Ctrl+C or at the length limit, `stopAndClose` sends stop and drains the socket.

Everything runs on one thread. Sending to the app never blocks. Errors are C++ exceptions,
caught in `main`.

## Stream to the app (protocol version 1)

TCP, little-endian, server to app only. A message is `u32 type`, `u32 length` (payload
only), payload.

| Type | Name | Payload |
|---|---|---|
| 1 | status | 56 bytes, below. First message, and again if the sample rate changes |
| 2 | audio | int16 mono samples |
| 3 | spectrum | one byte per bin, lowest frequency first |

| Offset | Status field | Type |
|---|---|---|
| 0 | magic, the bytes `VRSD` | u32 |
| 4 | protocol version (1) | u32 |
| 8 | audio rate | u32 |
| 12 | spectrum bins | u32 |
| 16 | station frequency, Hz | f64 |
| 24 | spectrum centre, Hz | f64 |
| 32 | spectrum width, Hz | f64 |
| 40 | channel bandwidth, Hz | f32 |
| 44 | level of byte 0, dB | f32 |
| 48 | level of byte 255, dB | f32 |
| 52 | mode: 0 AM, 1 USB, 2 LSB | u32 |

Bin `i` of `N` is at `centre + (i - N/2) * width / N`. 0 dB is full scale.

Limits that keep delay low: the server drops whole audio or spectrum messages once 64 KiB
is waiting (`MAX_BACKLOG`). The Godot client keeps at most `MAX_DELAY_SECONDS` (0.3) of
audio waiting and starts playing again after collecting `CUSHION_SECONDS` (0.1).

## Receiver chain

```
IQ -> RxVFO (shift, resample to IF rate, channel filter)
   -> AM<float> or SSB<float> (includes SDR++'s AGC)
   -> PolyphaseResampler -> 48 kHz mono
```

| Mode | IF rate | Default bandwidth | Channel centre |
|---|---|---|---|
| AM | 15 kHz | 10 kHz | station |
| USB | 24 kHz | 2.8 kHz | station + bandwidth/2 |
| LSB | 24 kHz | 2.8 kHz | station - bandwidth/2 |

## SDR++ Server protocol subset used

A packet is `u32 type`, `u32 size` (header included), then the payload, little-endian.
A command payload is `u32 id` plus arguments.

| Direction | Command | Argument |
|---|---|---|
| to server | start (2), stop (3) | none |
| to server | set frequency (4) | f64 Hz |
| to server | set sample type (6) | u8: 0 int8, 1 int16, 2 float32 |
| to server | set compression (7) | u8 bool |
| from server | sample rate (0x80) | f64 Hz |
| from server | disconnect (0x81) | none: another client is connected |

A baseband packet (type 2) is `u16 compression`, `u16 sample type`, `f32 scaler`, then
interleaved IQ. An integer sample times `scaler / 32768` (int16) or `scaler / 128` (int8)
gives the float value.

## Upstream behaviour to know (SDR++ `cd06c7d`)

- `server_protocol.h` includes a GUI header, so `protocol.h` redeclares what is needed.
- The server crashes at startup when no source module registers (`server.cpp`).
- On each new connection the server stops the radio and resets the sample type, so the
  client sends all its settings every time. It accepts one client.
- `RationalResampler` shifts by a negative amount when upsampling (undefined behaviour),
  so `Receiver` uses `PolyphaseResampler` for the step to 48 kHz. `RxVFO` still uses
  `RationalResampler`, only to downsample; it prints a `[Resamp]` line.

## Where to change things

| To change | Edit |
|---|---|
| Add a demodulation mode | `Mode` and `modeInfo`, `Receiver` constructor, `--mode` in `parse`, `MODES` in `listen.py`, tests |
| Change the stream format | `stream_protocol.h`, `stream_server.cpp`, `vrsdr_client.gd`, `listen.py`, raise `VERSION` in all three |
| Send a new server command | `proto::Command`, a method on `SdrppClient` |
| Recording level | `OUTPUT_GAIN` in `main.cpp` |
| SDR++ version | `SDRPP_COMMIT` in `CMakeLists.txt`; rebuild SDR++ Server from the same commit |
