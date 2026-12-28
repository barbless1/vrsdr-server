# Codebase index

Version 0.1.0. Update this file and the README with every change.

```
vrsdr-server/
├── CMakeLists.txt        build, SDR++ pin, tests
├── README.md             what it is, install, run
├── INDEX.md              this file
├── LICENSE               GPL-3.0
├── .gitignore
├── src/
│   ├── main.cpp          command line and main loop
│   ├── protocol.h        SDR++ Server wire format
│   ├── sdrpp_client.h    SDR++ Server connection
│   ├── sdrpp_client.cpp
│   ├── receiver.h        IQ to audio
│   ├── receiver.cpp
│   ├── wav_writer.h      WAV output
│   └── wav_writer.cpp
└── tests/
    ├── test_receiver.cpp DSP test with synthetic signals
    └── e2e_test.py       whole chain with a simulated radio
```

## Files

| File | Responsibility | Main symbols |
|---|---|---|
| `src/main.cpp` | Parses options, runs the session, handles Ctrl+C | `Options`, `parse`, `run`, `handleControl`, `OUTPUT_GAIN` |
| `src/protocol.h` | Packet types, command ids, sample types | namespace `vrsdr::proto` |
| `src/sdrpp_client.*` | TCP connection, packet framing, commands, IQ decoding | `SdrppClient`, `Packet`, `decodeBaseband` |
| `src/receiver.*` | Channel filter, demodulator, resampling to 48 kHz | `Receiver`, `ReceiverSettings`, `Mode`, `modeInfo` |
| `src/wav_writer.*` | 16-bit mono WAV, header completed on close | `WavWriter` |
| `tests/test_receiver.cpp` | Tone and rejection checks on `Receiver` | `synthesize`, `demodulate`, `expectTone` |
| `tests/e2e_test.py` | Fake `rtl_tcp` radio plus a real SDR++ Server | `FakeRadio`, `check_tone`, `main` |

The `vrsdr_core` library holds everything in `src/` except `main.cpp`, so tests can
link it.

## Data flow

1. `run` creates an `SdrppClient` and waits for the server to announce its sample rate.
2. It sends: 16-bit samples, compression off, frequency (`--freq` minus `--offset`),
   start.
3. For each baseband packet: `decodeBaseband` -> `Receiver::process` -> multiply by
   `OUTPUT_GAIN` (0.5) -> `WavWriter::write`.
4. On Ctrl+C or at the length limit, `stopAndClose` sends stop and drains the socket.

Everything runs on one thread. Errors are C++ exceptions, caught in `main`.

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

## Protocol subset used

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
| Add a demodulation mode | `Mode` and `modeInfo`, `Receiver` constructor, `--mode` in `parse`, tests |
| Send a new server command | `proto::Command`, a method on `SdrppClient` |
| Recording level | `OUTPUT_GAIN` in `main.cpp` |
| SDR++ version | `SDRPP_COMMIT` in `CMakeLists.txt`; rebuild SDR++ Server from the same commit |
