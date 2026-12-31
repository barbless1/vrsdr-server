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
│   ├── audio_spectrum.h   audio to spectrum rows
│   ├── audio_spectrum.cpp
│   ├── rds.h               RDS of FM stations
│   ├── rds.cpp
│   ├── spectrum.h          IQ to spectrum rows
│   ├── spectrum.cpp
│   ├── stream_protocol.h   app wire format
│   ├── stream_server.h     app connection
│   ├── stream_server.cpp
│   ├── wav_writer.h        WAV output
│   └── wav_writer.cpp
├── godot/
│   ├── vrsdr_client.gd     link to the server from the Godot app
│   ├── control_panel.gd    wires XR Tools knobs and buttons to the client
│   ├── guarded_switch.gd   toggle switch under a flip-up cover
│   ├── portable_radio.gd   makes the receiver and other items portable
│   ├── data_cable.gd       cable from an item to the receiver
│   ├── rds_screen.gd       front of the RDS decoder
│   ├── front_handle.gd     handle gripped from the front only
│   ├── waterfall.gd       screen with the spectrum of the sound
│   ├── waterfall.gdshader its scrolling and colours
│   ├── web_picture.gd      a screen showing a picture from the internet
│   └── gif_reader.gd       GIF to Image, which Godot cannot do
├── tools/
│   └── listen.py           the same link in a terminal
└── tests/
    ├── test_receiver.cpp   audio, live changes and squelch
    ├── test_rds.cpp        RDS from bits, and through a simulated FM station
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
| `src/audio_spectrum.*` | FFT of the sound (2048 points, 20 rows a second), stretched to 256 bins | `AudioSpectrum` |
| `src/rds.*` | 57 kHz subcarrier to bits, bits to information | `RdsReceiver`, `RdsDecoder`, `RdsInfo`, `rdsTypeName` |
| `src/spectrum.*` | Windowed FFT, dB, one byte per bin | `Spectrum` |
| `src/stream_protocol.h` | Message types between server and app | namespace `vrsdr::stream` |
| `src/stream_server.*` | Non-blocking TCP server for one app | `StreamServer` |
| `src/wav_writer.*` | 16-bit mono WAV, header completed on close | `WavWriter` |
| `godot/vrsdr_client.gd` | Connects, reconnects, plays audio, sends changes | `VRsdrClient` |
| `godot/control_panel.gd` | Knob and button handlers, knobs follow the radio | `_on_tuning`, `_on_status`, `_steady`, `_show` (displays and level bar) |
| `godot/guarded_switch.gd` | Cover, lever and lamp of an aircraft-style switch | `VRsdrSwitch`, `toggled`, `set_on` |
| `godot/portable_radio.gd` | An item gripped at one part only; let go, glides to the nearest place | `VRsdrPortable`, `can_pick_up` |
| `godot/data_cable.gd` | Finds a socket, draws the cable while it moves, says when it is plugged | `VRsdrDataCable`, `plugged`, `unplugged`, `_stretch` |
| `godot/rds_screen.gd` | Power, brightness, lamps and texts of the RDS decoder; takes the client from the receiver its cable is in | `VRsdrRdsScreen`, `_toggle`, `_on_plugged`, `_show` |
| `godot/front_handle.gd` | Refuses a hand that is not in front. `@tool`, because XR Tools' hinge connects to it in the editor | `VRsdrFrontHandle.can_pick_up` |
| `godot/waterfall.gd`, `.gdshader` | One 256 x 192 picture whose rows are used in turns; only the shader knows which is the newest | `VRsdrWaterfall._on_row` |
| `godot/web_picture.gd` | Downloads a picture hourly, keeps it on disk, decodes it in a thread | `VRsdrWebPicture`, `_download`, `_decode`, `_show` |
| `godot/gif_reader.gd` | First picture of a GIF: LZW, interlacing, transparency | `VRsdrGif.read` |
| `tools/listen.py` | Terminal client, also used by the end-to-end test | `read_message`, `parse_status`, `send_command`, `peak` |
| `tests/e2e_test.py` | Fake `rtl_tcp` radio plus a real SDR++ Server | `FakeRadio`, `AppLink`, `check_streaming`, `check_controls`, `check_rds`, `check_source` (SDR++'s Network source is the second radio) |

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
5. When anything changed, the new status is sent; the same for the RDS information.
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
- **Choice of SDR:** the role `source` is SDR++ Server's own selector. After the change the
  frequency is sent again, because the new source does not know it. If no packet comes for
  5 s (`SdrppTimeout`), `Radio::giveUpSource` returns to the source before. In the app, the
  source knob sends its choice when let go (`_on_source_released`) and, like every knob,
  follows the status (`_show_source`), so it turns back by itself.
- **Squelch:** measured on the filtered channel, applied to the audio. It closes after
  0.3 s more than 2 dB below the threshold.
- **Dead links:** the server always sends audio, zeros when squelched, so the Godot client
  reconnects after `SILENCE_SECONDS` (6) without data. The server itself gives up on
  SDR++ Server after 5 s.
- **Knobs:** `control_panel.gd` leaves a held knob alone and corrects it on release. It
  makes a held handle `top_level`: as a child of the knob it turns, it would otherwise be
  dragged along, and the knob would creep on in a still hand.

## Stream between server and app (protocol version 4)

TCP, little-endian. A message is `u32 type`, `u32 length` (payload only), payload.

| Server to app | Name | Payload |
|---|---|---|
| 1 | status | JSON, below. On connect and after any change |
| 2 | audio | int16 mono samples at `audio_rate` |
| 3 | spectrum | one byte per bin, lowest frequency first |
| 4 | level | f32 channel level in dB, u32 squelch open |
| 5 | error | JSON `{"error": "..."}` |
| 6 | RDS | JSON, below, or `null`. On connect and after any change |
| 7 | audio spectrum | f32 highest frequency in Hz, then 256 bytes from 0 Hz, on the scale of 3 |

Status keys: `protocol`, `ack` (number of the last command handled), `audio_rate`,
`station_hz`, `center_hz`, `span_hz`, `mode`, `bandwidth_hz`, `bandwidth_min_hz`,
`bandwidth_max_hz`, `squelch_db` (null: off), `spectrum`, `fft_size`, `db_min`, `db_max`,
`controls`.

RDS keys: `pi` (4 hex digits), `name`, `text`, `type`, `type_name`, `tp`, `ta`, `time`.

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

Limits that keep delay low: the server drops whole audio, spectrum or level messages once
64 KiB is waiting (`MAX_BACKLOG`). Status, errors and RDS are never dropped: they are sent
only when something changes, so a lost one would leave the app wrong for good. The Godot client keeps at most `MAX_DELAY_SECONDS` (0.3) of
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

## RDS

`Receiver` hands the FM signal to `RdsReceiver` before the de-emphasis, which would weaken
the 57 kHz subcarrier.

- **Bits:** shift by 57 kHz -> resample to 19 kHz (16 samples per bit) -> matched filter ->
  the strongest of the 16 instants -> phase loop -> differential decoding.
- **Blocks:** one wrong symbol (two bits side by side) is repaired, which gains about 2 dB.
  A repair can be wrong, so its text must come twice, and it never sets the clock, a flag or
  the station code. A station code must come twice in a row.
- **Texts** are shown only when complete. Many stations change their name all the time (real
  example: `TCHAIKOV`, then `IKOVSKY`), so its four pieces must come in one go; from a weak
  station whose name never changed, each piece three times.
- `ta` is only set together with `tp`. Alone, that bit is about other stations (EON).
- **AFC** (`Receiver::centre`, every FM station): the mean of the demodulated signal moves the
  channel, up to 30 kHz. Real stations lost RDS from 10 to 40 kHz off, with good sound.
- Everything is forgotten 10 s after the last good block, when tuning 50 kHz away
  (`RDS_KEEP_HZ`; fine tuning keeps it), and when the mode, SDR or sample rate changes.
- SDR++'s own `RDSDemod` and `rds::Decoder` were tried and not used: with a simulated
  station they garbled the text with 5 dB more signal, repaired blocks into wrong letters, and
  have no clock.
- Not decoded: alternative frequencies, programme type name (PTYN), RT+, TMC, EON.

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
| Decode more of RDS | `RdsDecoder::group`, `RdsInfo`, `Radio::rds`, `test_rds.cpp` |
| Recording level | `OUTPUT_GAIN` in `main.cpp` |
| SDR++ version | `SDRPP_COMMIT` in `CMakeLists.txt`; rebuild SDR++ Server from the same commit |
