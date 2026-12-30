# Codebase index

Version 0.3.0. Update this file and the README with every change.

```
vrsdr-server/
├── CMakeLists.txt          build, SDR++ pin, tests
├── README.md               what it is, install, run, use from Godot
├── INDEX.md                this file
├── LICENSE                 GPL-3.0
├── .gitignore
├── src/
│   ├── main.cpp            command line and main loop
│   ├── radio.h             settings, controls and the app's commands
│   ├── radio.cpp
│   ├── source_controls.h   the radio's controls as SDR++ describes them
│   ├── source_controls.cpp
│   ├── protocol.h          SDR++ Server wire format
│   ├── sdrpp_client.h      SDR++ Server connection
│   ├── sdrpp_client.cpp
│   ├── receiver.h          IQ to audio, level, squelch
│   ├── receiver.cpp
│   ├── spectrum.h          IQ to spectrum rows
│   ├── spectrum.cpp
│   ├── stream_protocol.h   app wire format
│   ├── stream_server.h     app connection
│   ├── stream_server.cpp
│   ├── wav_writer.h        WAV output
│   └── wav_writer.cpp
├── godot/
│   ├── vrsdr_client.gd     link to the server from the Godot app
│   └── control_panel.gd    wires XR Tools knobs and buttons to the client
├── tools/
│   └── listen.py           the same link in a terminal
└── tests/
    ├── test_receiver.cpp   audio, live changes and squelch
    ├── test_stream.cpp     spectrum rows and the app connection
    ├── test_controls.cpp   reading the radio's control list
    ├── e2e_test.py         whole chain with a simulated radio
    ├── godot_client_test.gd   receiving in headless Godot
    └── godot_control_test.gd  every setting from headless Godot
```

## Files

| File | Responsibility | Main symbols |
|---|---|---|
| `src/main.cpp` | Options, session loop, Ctrl+C | `Options`, `parse`, `run`, `handleControl`, `OUTPUT_GAIN` |
| `src/radio.*` | Current settings, commands, retuning, status JSON | `Radio`, `RadioConfig` |
| `src/source_controls.*` | Parses SDR++'s control list, builds changes, assigns roles | `Control`, `parseControls`, `controlAction`, `ROLES` |
| `src/protocol.h` | SDR++ packet types, command ids, sample types | namespace `vrsdr::proto` |
| `src/sdrpp_client.*` | TCP connection to SDR++, framing, commands, IQ decoding | `SdrppClient`, `Packet`, `decodeBaseband` |
| `src/receiver.*` | Channel filter, demodulator, resampling, level, squelch | `Receiver`, `ReceiverSettings`, `Mode`, `modeInfo` |
| `src/spectrum.*` | Windowed FFT, dB, one byte per bin | `Spectrum` |
| `src/stream_protocol.h` | Message types between server and app | namespace `vrsdr::stream` |
| `src/stream_server.*` | Non-blocking TCP server for one app | `StreamServer` |
| `src/wav_writer.*` | 16-bit mono WAV, header completed on close | `WavWriter` |
| `godot/vrsdr_client.gd` | Connects, reconnects, plays audio, sends changes | `VRsdrClient` |
| `godot/control_panel.gd` | Knob and button handlers, knobs follow the radio | `_on_tuning`, `_on_status`, `_steady` |
| `tools/listen.py` | Terminal client, also used by the end-to-end test | `read_message`, `parse_status`, `send_command`, `peak` |
| `tests/e2e_test.py` | Fake `rtl_tcp` radio plus a real SDR++ Server | `FakeRadio`, `AppLink`, `check_streaming`, `check_controls` |

The `vrsdr_core` library holds everything in `src/` except `main.cpp`, so tests can
link it.

## Data flow

1. `run` opens the app port (with `--listen`), creates an `SdrppClient` and waits for
   SDR++ Server to announce its sample rate.
2. `Radio::start` sends: 16-bit samples, compression off, frequency, start, and asks for
   the control list.
3. Each turn of the loop, `StreamServer::service` accepts a new app, reads its commands
   and sends what is pending. `Radio::runCommands` carries the commands out.
4. For each baseband packet: `decodeBaseband` -> `Radio::process` (`Receiver`) ->
   multiply by `OUTPUT_GAIN` (0.5) -> `WavWriter::write` and
   `StreamServer::sendAudio`. While an app is connected, the IQ also goes to the spectrum,
   and the level is sent 10 times a second.
5. When anything changed, the new status is sent.
6. On Ctrl+C or at the length limit, `stopAndClose` sends stop and drains the socket.

Everything runs on one thread. Sending to the app never blocks. Errors are C++ exceptions,
caught in `main`; a refused command is reported to the app.

## How changes work

- **Tuning:** inside the central 90 % of the spectrum only the receiver moves. Outside it,
  the radio is retuned to `--offset`'s default below the station, or closer if the channel
  would not fit (`Radio::defaultOffset`; FM at low sample rates) or the radio would go
  below 10 kHz. A new mode or a wider bandwidth retunes the radio in the same way.
- **Sample rate:** if a new rate is too low for the FM bandwidth, the default bandwidth is
  used; if it is below 250 kS/s, the mode goes back to AM.
- **Radio controls:** SDR++ Server describes the source's widgets (GUI-free, serialised).
  A change goes back as a "UI action". The server then reports the widgets again, and
  `Radio` holds further commands until it has (2 s at most), because one change can lock
  another (the AGC locks the gain).
- A greyed-out control is refused if it is a gain (the AGC drives it). Otherwise it is one
  that needs the radio stopped: `Radio` sends stop, the change, start.
- **Squelch:** measured on the filtered channel, applied to the audio. It closes after
  0.3 s more than 2 dB below the threshold.
- **Dead links:** the server always sends audio, zeros when squelched, so the Godot client
  reconnects after `SILENCE_SECONDS` (6) without data. The server itself gives up on
  SDR++ Server after 5 s.
- **Knobs:** `control_panel.gd` leaves a held knob alone and corrects it on release. It
  makes a held handle `top_level`: as a child of the knob it turns, it would otherwise be
  dragged along, and the knob would creep on in a still hand.

## Stream between server and app (protocol version 2)

TCP, little-endian. A message is `u32 type`, `u32 length` (payload only), payload.

| Server to app | Name | Payload |
|---|---|---|
| 1 | status | JSON, below. On connect and after any change |
| 2 | audio | int16 mono samples at `audio_rate` |
| 3 | spectrum | one byte per bin, lowest frequency first |
| 4 | level | f32 channel level in dB, u32 squelch open |
| 5 | error | JSON `{"error": "..."}` |

Status keys: `protocol`, `ack` (number of the last command handled), `audio_rate`,
`station_hz`, `center_hz`, `span_hz`, `mode`, `bandwidth_hz`, `bandwidth_min_hz`,
`bandwidth_max_hz`, `squelch_db` (null: off), `spectrum`, `fft_size`, `db_min`, `db_max`,
`controls`.

Each control: `id`, `role`, `name`, `type` (`slider`, `choice`, `toggle`), `value`,
`enabled`; sliders add `min`, `max`, `step` (`min` is the knob's left end and may exceed
`max`); choices add `options`.

App to server, type 1, at most 4 KB of JSON:

```json
{"set": "frequency", "value": 9700000, "seq": 7}
{"set": "control", "id": "rf_gain", "position": 0.5, "seq": 8}
```

`set` is `frequency`, `mode`, `bandwidth`, `squelch`, `spectrum` or `control`. A control
takes `value`, or `position` (0 to 1). `seq` is echoed back as `ack`.

Bin `i` of `N` is at `center_hz + (i - N/2) * span_hz / N`. 0 dB is full scale.

Limits that keep delay low: the server drops whole audio or spectrum messages once 64 KiB
is waiting (`MAX_BACKLOG`). The Godot client keeps at most `MAX_DELAY_SECONDS` (0.3) of
audio waiting and starts playing again after collecting `CUSHION_SECONDS` (0.1).

## Receiver chain

```
IQ -> RxVFO (shift, resample to IF rate, channel filter)
   -> AM<float> or SSB<float> (includes SDR++'s AGC), or
      Quadrature -> Deemphasis<float> 50 us (FM, no AGC)
   -> PolyphaseResampler -> 48 kHz mono
```

| Mode | IF rate | Default bandwidth | Channel centre |
|---|---|---|---|
| AM | 15 kHz | 10 kHz | station |
| USB | 24 kHz | 2.8 kHz | station + bandwidth/2 |
| LSB | 24 kHz | 2.8 kHz | station - bandwidth/2 |
| FM | 250 kHz | 150 kHz | station |

FM is the only mode resampled downwards, so its last filter cuts at 15 kHz (4 kHz
transition) to remove the stereo pilot and prevent aliasing. The deviation is fixed at
75 kHz = full scale; SDR++ uses bandwidth / 2, which would change the volume with the
bandwidth. Above about 200 kHz bandwidth the radio's DC spike falls inside the channel.

## SDR++ Server protocol subset used

A packet is `u32 type`, `u32 size` (header included), then the payload, little-endian.
A command payload is `u32 id` plus arguments.

| Direction | Command | Argument |
|---|---|---|
| to server | start (2), stop (3) | none |
| to server | set frequency (4) | f64 Hz |
| to server | set sample type (6) | u8: 0 int8, 1 int16, 2 float32 |
| to server | set compression (7) | u8 bool |
| to server | get controls (0) | none; answered by an acknowledgement with the widget list |
| to server | change control (1) | u8 send back, widget id, value |
| from server | sample rate (0x80) | f64 Hz |
| from server | disconnect (0x81) | none: another client is connected |

A baseband packet (type 2) is `u16 compression`, `u16 sample type`, `f32 scaler`, then
interleaved IQ. An integer sample times `scaler / 32768` (int16) or `scaler / 128` (int8)
gives the float value.

## Upstream behaviour to know (SDR++ `cd06c7d`)

- `server_protocol.h` includes a GUI header, so `protocol.h` redeclares what is needed.
- The widget list format is in `gui/smgui.cpp`. The server applies a change even to a
  greyed-out widget, so the check is ours.
- SDRplay draws its gain sliders from high to low values (gain reduction).
- The server crashes at startup when no source module registers (`server.cpp`).
- On each new connection the server stops the radio and resets the sample type, so the
  client sends all its settings every time. It accepts one client.
- `RationalResampler` shifts by a negative amount when upsampling (undefined behaviour),
  so `Receiver` uses `PolyphaseResampler` for the step to 48 kHz. `RxVFO` still uses
  `RationalResampler`, only to downsample; it prints a `[Resamp]` line.

## Where to change things

| To change | Edit |
|---|---|
| Add a demodulation mode | `Mode`, `modeInfo`, `Receiver` constructor, `MODE_NAMES` in `radio.cpp`, `--mode` in `parse`, `control_panel.gd`, tests |
| Add a setting the app can change | `Radio::apply` and `Radio::status`, a setter in `vrsdr_client.gd`, `SETTINGS` in `listen.py`, tests |
| Name a control of another radio | `ROLES` in `source_controls.cpp` |
| Change the stream format | `stream_protocol.h`, `stream_server.cpp`, `vrsdr_client.gd`, `listen.py`, raise `VERSION` in all three |
| Send a new SDR++ command | `proto::Command`, a method on `SdrppClient` |
| Recording level | `OUTPUT_GAIN` in `main.cpp` |
| SDR++ version | `SDRPP_COMMIT` in `CMakeLists.txt`; rebuild SDR++ Server from the same commit |
