#!/usr/bin/env python3
"""End-to-end test: simulated radio -> SDR++ Server -> vrsdr-server -> app.

The radio is a fake rtl_tcp server, so no SDR hardware is needed. SDR++ runs with
a temporary configuration directory and never touches your own settings.

    python3 tests/e2e_test.py build/vrsdr-server [--sdrpp PATH]
"""
import argparse
import json
import math
import os
import random
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave

SOURCE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, os.path.join(SOURCE, "tools"))
from listen import (MSG_AUDIO, MSG_AUDIO_SPECTRUM, MSG_ERROR, MSG_LEVEL, MSG_RDS, MSG_SIGNALS, MSG_SPECTRUM,  # noqa: E402
                    MSG_STATUS, parse_status, peak, read_message, send_command, spectrum_row)

IQ_RATE = 2_048_000
RDS_RATE = 250_000            # the FM station sends RDS at this sample rate
RDS_OFFSET = 37_500           # where vrsdr-server puts it then
NETWORK_RATE = 1_000_000      # of the second radio
STATION = 7_200_000          # Hz, AM
FM_STATION = 98_000_000      # Hz, with the same tone at 50 kHz deviation
TONE = 1000                  # Hz, AM modulation of the station
AUDIO_RATE = 48_000
FFT_SIZE = 4096
BIN_HZ = IQ_RATE / FFT_SIZE


def rds_bits():
    """19 groups, as the standard encodes them: name, text and clock of one station."""
    def checkword(data):
        rest = data << 10
        for bit in range(25, 9, -1):
            if rest >> bit & 1:
                rest ^= 0x5B9 << (bit - 10)
        return rest

    bits = []

    def group(b, c, d):
        for data, offset in ((0xF2A1, 0x0FC), (b, 0x198), (c, 0x168), (d, 0x1B4)):
            block = data << 10 | checkword(data) ^ offset
            bits.extend(block >> i & 1 for i in range(25, -1, -1))

    def pair(text, at):
        return ord(text[at]) << 8 | ord(text[at + 1])

    def name():
        for i in range(4):  # programme type 10, traffic programme
            group(1 << 10 | 10 << 5 | 1 << 3 | i, 0xE0E0, pair("TEST FM ", 2 * i))

    text = "RDS all the way\x82 there\r "
    name()
    for i in range(6):
        group(2 << 12 | 1 << 10 | 10 << 5 | i, pair(text, 4 * i), pair(text, 4 * i + 2))
    name()
    day, hour, minute = 61404, 22, 5  # 2026-12-30, 22:05 UTC; local time is an hour ahead
    group(4 << 12 | 1 << 10 | 10 << 5 | day >> 15, day << 1 & 0xFFFF | hour >> 4,
          (hour & 15) << 12 | minute << 6 | 2)
    name()
    return bits


def rds_waveform():
    """One value per sample at RDS_RATE: 4000 samples for each 19 bits, peak about 1.5."""
    def pulse(t):  # in bits
        d = 1 - 64 * t * t
        return math.pi / 4 if abs(d) < 1e-6 else math.cos(4 * math.pi * t) / d

    bits, state, points = rds_bits(), 0, []
    for bit in bits:
        state ^= bit
        points.append(1 if state else -1)
    # 19 bits hold a whole number of samples: only 4000 x 5 pulse values are needed.
    shape = []
    for n in range(4000):
        at = n * 19 / 4000
        shape.append((int(at), [pulse(at % 1 - k - 0.25) - pulse(at % 1 - k - 0.75)
                                for k in range(-2, 3)]))
    out = []
    for start in range(0, len(points), 19):
        for bit, values in shape:
            out.append(sum(points[(start + bit + k) % len(points)] * v
                           for k, v in zip(range(-2, 3), values)))
    return out


class FakeRadio:
    """Speaks just enough rtl_tcp to act as a radio receiving an AM and an FM station.

    The signal is 10 ms long, a whole number of cycles of any multiple of 100 Hz, and is
    repeated for ever. Only at RDS_RATE does the FM station send RDS: that takes longer."""

    def __init__(self):
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        self.center = None
        self.rate = IQ_RATE
        self.received = []  # (command, value), for the tests
        self.blocks = {}
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            connection, _ = self.server.accept()
            threading.Thread(target=self._commands, args=(connection,), daemon=True).start()
            threading.Thread(target=self._stream, args=(connection,), daemon=True).start()

    def _commands(self, connection):
        pending = b""
        try:
            while data := connection.recv(1024):
                pending += data
                while len(pending) >= 5:
                    command, value = struct.unpack(">BI", pending[:5])
                    pending = pending[5:]
                    self.received.append((command, value))
                    if command == 1:  # set frequency
                        self.center = value
                    elif command == 2:  # set sample rate
                        self.rate = value
        except OSError:
            pass

    def _rds_signal(self):
        samples = bytearray()
        phase = 0.0
        for n, rds in enumerate(rds_waveform()):
            t = n / RDS_RATE
            deviation = (50_000 * math.sin(2 * math.pi * TONE * t)
                         + 2_000 * rds * math.cos(2 * math.pi * 57_000 * t))
            phase += 2 * math.pi * (RDS_OFFSET + deviation) / RDS_RATE
            samples.append(round(128 + 127 * 0.4 * math.cos(phase)))
            samples.append(round(128 + 127 * 0.4 * math.sin(phase)))
        return bytes(samples)

    def _block(self, center, rate):
        if (center, rate) not in self.blocks:
            if rate == RDS_RATE and FM_STATION - center == RDS_OFFSET:
                self.blocks[center, rate] = self._rds_signal()
                return self.blocks[center, rate]
            is_fm = abs(FM_STATION - center) < rate / 2
            offset = (FM_STATION if is_fm else STATION) - center
            if abs(offset) >= rate / 2:  # out of the received spectrum: no station
                self.blocks[center, rate] = bytes([128]) * (rate // 100 * 2)
                return self.blocks[center, rate]
            samples = bytearray()
            noise = random.Random(1)
            for n in range(rate // 100):
                t = n / rate
                envelope = 0.4 * (1 + 0.5 * math.sin(2 * math.pi * TONE * t))
                phase = 2 * math.pi * offset * t
                if is_fm:
                    envelope = 0.4
                    phase -= 50_000 / TONE * math.cos(2 * math.pi * TONE * t)
                # A trace of noise: without any, the rounding turns into false stations.
                samples.append(round(128 + 127 * envelope * math.cos(phase) + noise.gauss(0, 0.7)))
                samples.append(round(128 + 127 * envelope * math.sin(phase) + noise.gauss(0, 0.7)))
            self.blocks[center, rate] = bytes(samples)
        return self.blocks[center, rate]

    def _stream(self, connection):
        try:
            connection.sendall(b"RTL0" + struct.pack(">II", 5, 29))
            while self.center is None:
                time.sleep(0.01)
            due = time.monotonic()
            at = 0
            while True:
                size = self.rate // 100 * 2
                block = self._block(self.center, self.rate)
                at %= len(block)
                connection.sendall((block[at:] + block)[:size] if at else block[:size])
                at += size
                due += 0.01
                time.sleep(max(0.0, due - time.monotonic()))
        except OSError:
            pass


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def is_listening(port):
    # Look in the kernel's table: a probe connection would occupy the server.
    with open("/proc/net/tcp") as table:
        for line in table.readlines()[1:]:
            fields = line.split()
            if fields[3] == "0A" and int(fields[1].split(":")[1], 16) == port:
                return True
    return False


def read_wav(path):
    with wave.open(path, "rb") as f:
        assert f.getframerate() == AUDIO_RATE, "sample rate"
        assert f.getnchannels() == 1, "channel count"
        assert f.getsampwidth() == 2, "sample width"
        data = f.readframes(f.getnframes())
    return [v / 32768 for v in struct.unpack("<%dh" % (len(data) // 2), data)]


def check_tone(samples):
    """The second second of audio must be essentially a pure TONE."""
    window = samples[AUDIO_RATE:2 * AUDIO_RATE]
    assert len(window) == AUDIO_RATE, "not enough audio"
    re = sum(v * math.cos(2 * math.pi * TONE * i / AUDIO_RATE) for i, v in enumerate(window))
    im = sum(v * math.sin(2 * math.pi * TONE * i / AUDIO_RATE) for i, v in enumerate(window))
    tone = 2 * (re * re + im * im) / len(window) ** 2
    total = sum(v * v for v in window) / len(window)
    peak = max(abs(v) for v in window)
    assert total > 0.01, f"audio is too quiet (power {total})"
    assert peak < 0.99, f"audio is clipping (peak {peak})"
    assert tone / total > 0.95, f"tone purity is only {tone / total:.3f}"
    return tone / total, peak


def wait_until_listening(port, process, what):
    deadline = time.monotonic() + 20
    while not is_listening(port):
        assert process.poll() is None, f"{what} exited at startup"
        assert time.monotonic() < deadline, f"{what} did not start"
        time.sleep(0.05)


def wait_for_line(process, text, timeout=30):
    """Waits until vrsdr-server prints a line containing text."""
    found = threading.Event()

    def read():
        for line in process.stdout:
            if text in line:
                found.set()
                return

    threading.Thread(target=read, daemon=True).start()
    assert found.wait(timeout), f"vrsdr-server never printed {text!r}"


def stop(process):
    """Ctrl+C for vrsdr-server; returns its output."""
    process.send_signal(signal.SIGINT)
    out, err = process.communicate(timeout=20)
    assert process.returncode == 0, out + err
    return out


def connect(port):
    app = socket.create_connection(("127.0.0.1", port), timeout=10)
    kind, payload = read_message(app)
    assert kind == MSG_STATUS, "the first message must be the status"
    return app, parse_status(payload)


def share(samples, frequency):
    """Share of the samples' power that is in one frequency, their mean apart."""
    mean = sum(samples) / len(samples)
    re = sum((v - mean) * math.cos(2 * math.pi * frequency * i / AUDIO_RATE)
             for i, v in enumerate(samples))
    im = sum((v - mean) * math.sin(2 * math.pi * frequency * i / AUDIO_RATE)
             for i, v in enumerate(samples))
    total = sum((v - mean) ** 2 for v in samples) / len(samples)
    return 2 * (re * re + im * im) / len(samples) ** 2 / total if total else 0.0


def wait_for(condition, what):
    deadline = time.monotonic() + 10
    while not condition():
        assert time.monotonic() < deadline, f"timed out waiting for {what}"
        time.sleep(0.05)


class AppLink:
    """A test app: sends commands and keeps up with the stream meanwhile."""

    def __init__(self, port):
        self.sock, self.status = connect(port)
        self.sequence = 0
        self.errors = []
        self.rds = None
        self.sound = None  # (highest frequency, row) of the audio spectrum
        self.sound_rows = 0
        self.signals = None

    def read(self):
        kind, payload = read_message(self.sock)
        if kind == MSG_STATUS:
            self.status = parse_status(payload)
        elif kind == MSG_RDS:
            self.rds = json.loads(payload)
        elif kind == MSG_AUDIO_SPECTRUM:
            self.sound = (struct.unpack_from("<f", payload)[0], payload[4:])
            self.sound_rows += 1
        elif kind == MSG_SIGNALS:
            self.signals = json.loads(payload)
        elif kind == MSG_ERROR:
            self.errors.append(json.loads(payload)["error"])
        return kind, payload

    def wait(self, done, what):
        deadline = time.monotonic() + 10
        while not done():
            assert time.monotonic() < deadline, f"timed out waiting for {what}: {self.status}"
            self.read()

    def post(self, name, value=None, **extra):
        self.sequence += 1
        send_command(self.sock, {"set": name, "value": value, "seq": self.sequence, **extra})

    def answered(self):
        """Waits for every posted command; returns the refusals."""
        self.wait(lambda: self.status["ack"] >= self.sequence, "an answer")
        errors, self.errors = self.errors, []
        return errors

    def send(self, name, value=None, **extra):
        self.post(name, value, **extra)
        return self.answered()

    def control(self, role):
        return next(c for c in self.status["controls"] if c["role"] == role)

    def listen(self, seconds=1.0, settle=0.7):
        """Audio, spectrum rows and levels once a change has had time to arrive."""
        audio, rows, levels = bytearray(), [], []
        skip = int(settle * AUDIO_RATE) * 2
        end = skip + int(seconds * AUDIO_RATE) * 2
        while len(audio) < end:
            kind, payload = self.read()
            if kind == MSG_AUDIO:
                audio += payload
            elif len(audio) >= skip and kind == MSG_SPECTRUM:
                rows.append(payload)
            elif len(audio) >= skip and kind == MSG_LEVEL:
                levels.append(struct.unpack("<fI", payload))
        samples = struct.unpack("<%dh" % ((end - skip) // 2), audio[skip:end])
        return [v / 32768 for v in samples], rows, levels


def check_controls(start_server, radio):
    print("7. change settings from the app")
    port = free_port()
    process = start_server(port)
    app = AppLink(port)
    app.wait(lambda: app.status["controls"], "the radio's controls")
    gain = app.control("rf_gain")
    assert (gain["type"], gain["min"], gain["max"], gain["enabled"]) == ("slider", 0, 28, True), gain

    # Gain and AGC reach the radio. RTL-TCP commands: 3 = manual gain, 13 = gain step.
    radio.received.clear()
    assert app.send("control", id="rf_gain", position=1.0) == []
    wait_for(lambda: (13, 28) in radio.received, "the gain at the radio")
    assert app.send("control", True, id="agc") == []
    wait_for(lambda: (3, 0) in radio.received, "AGC on at the radio")
    assert not app.control("rf_gain")["enabled"], "the gain should be locked"
    refused = app.send("control", 5, id="rf_gain")
    assert refused and "AGC" in refused[0], refused
    radio.received.clear()
    assert app.send("control", False, id="agc") == []
    wait_for(lambda: (3, 1) in radio.received and (13, 28) in radio.received, "manual gain")

    # Sent back to back, the gain change must already see that the AGC locks it.
    app.post("control", True, id="agc")
    app.post("control", 3, id="rf_gain")
    refused = app.answered()
    assert len(refused) == 1 and "AGC" in refused[0], refused
    assert app.send("control", False, id="agc") == []

    # Tuning inside the spectrum leaves the radio alone; squelch mutes empty channels.
    radio.received.clear()
    assert app.send("frequency", STATION + 50_000) == []
    assert app.status["center_hz"] == STATION - 100_000
    assert app.send("squelch", -50) == []
    samples, _, levels = app.listen()
    assert max(map(abs, samples)) == 0, "the squelch must mute an empty channel"
    assert levels and all(db < -50 and not is_open for db, is_open in levels), levels
    assert app.send("frequency", STATION) == []
    samples, _, levels = app.listen()
    assert share(samples, TONE) > 0.95, "the station is back"
    assert all(db > -20 and is_open for db, is_open in levels), levels
    assert not any(command == 1 for command, _ in radio.received), "retuned needlessly"

    # Outside the spectrum the radio is retuned.
    assert app.send("frequency", 9_500_000) == []
    wait_for(lambda: (1, 9_400_000) in radio.received, "the radio to retune")
    assert app.status["center_hz"] == 9_400_000
    assert app.send("frequency", STATION) == []
    wait_for(lambda: (1, STATION - 100_000) in radio.received, "the radio to come back")

    # Below 110 kHz the usual offset would put the radio at a negative frequency.
    assert app.send("frequency", 50_000) == []
    assert app.status["center_hz"] == 10_000, app.status
    assert app.send("frequency", 5_000), "5 kHz was accepted"
    assert app.send("frequency", STATION) == []

    # USB, 500 Hz below the carrier: the carrier and upper sideband become 500 and 1500 Hz.
    assert app.send("squelch", None) == []
    assert app.send("mode", "usb") == []
    assert app.status["mode"] == "usb" and app.status["bandwidth_hz"] == 2800
    assert app.send("frequency", STATION - 500) == []
    samples, _, _ = app.listen()
    assert share(samples, 500) + share(samples, 1500) > 0.95, "USB audio"
    assert app.send("mode", "am") == []
    assert app.send("frequency", STATION) == []

    assert app.send("bandwidth", 40_000) and app.status["bandwidth_hz"] == 10_000
    assert app.send("bandwidth", 6000) == [] and app.status["bandwidth_hz"] == 6000
    assert app.send("bandwidth", 0) == [] and app.status["bandwidth_hz"] == 10_000

    assert app.send("spectrum", False) == []
    assert not app.listen(settle=0.2)[1], "spectrum rows while switched off"
    assert app.send("spectrum", True) == []
    assert len(app.listen(settle=0.2)[1]) > 10, "spectrum rows again"

    # The sample rate can only change with the radio stopped: the server does that.
    rates = app.control("sample_rate")["options"]
    before = app.control("sample_rate")["value"]
    assert not app.control("sample_rate")["enabled"]
    low = next(i for i, name in enumerate(rates) if name.startswith("1.024"))
    radio.received.clear()
    assert app.send("control", low, id="sample_rate") == []
    app.wait(lambda: app.status["span_hz"] == 1_024_000, "the new sample rate")
    wait_for(lambda: (2, 1_024_000) in radio.received, "the rate at the radio")
    samples, rows, _ = app.listen()
    assert share(samples, TONE) > 0.95, "audio after the restart"
    assert abs(peak(app.status, rows[-1])[0] - STATION) <= 1.5 * 1_024_000 / FFT_SIZE
    assert app.send("control", before, id="sample_rate") == []
    app.wait(lambda: app.status["span_hz"] == IQ_RATE, "the old sample rate")

    for command, value, extra in (("control", 1, {"id": "warp_drive"}), ("volume", 3, {}),
                                  ("mode", "dab", {}), ("frequency", "loud", {}),
                                  ("squelch", 20, {}), ("spectrum", 1, {})):
        assert app.send(command, value, **extra), f"{command} {value} was accepted"

    app.sock.sendall(b"GET / HTTP/1.1\r\n\r\n")  # not our protocol
    while app.sock.recv(65536):
        pass
    app.sock.close()
    stop(process)


def check_fm(start_server, radio):
    print("8. broadcast FM")

    def check_audio(app, what):
        samples, rows, _ = app.listen()
        peak_level = max(map(abs, samples))
        assert share(samples, TONE) > 0.95, f"{what}: share {share(samples, TONE):.3f}"
        # 50 of 75 kHz deviation, de-emphasis at 1 kHz, OUTPUT_GAIN.
        assert abs(peak_level - 0.318) < 0.05, f"{what}: peak {peak_level:.3f}"
        return rows

    # From an AM station to an FM one and back.
    port = free_port()
    process = start_server(port)
    app = AppLink(port)
    app.wait(lambda: app.status["controls"], "the radio's controls")
    assert app.send("mode", "fm") == []
    assert app.send("frequency", FM_STATION) == []
    status = app.status
    assert (status["mode"], status["bandwidth_hz"]) == ("fm", 150_000), status
    assert (status["bandwidth_min_hz"], status["bandwidth_max_hz"]) == (50_000, 250_000), status
    wait_for(lambda: radio.center == FM_STATION - 100_000, "the radio to retune")
    check_audio(app, "FM")
    assert app.send("bandwidth", 200_000) == []
    check_audio(app, "FM, wider")

    # At 250 kS/s the channel only fits closer to the centre, and 200 kHz still does.
    rates = app.control("sample_rate")["options"]
    before = app.control("sample_rate")["value"]
    low = next(i for i, name in enumerate(rates) if name.startswith("250"))
    assert app.send("control", low, id="sample_rate") == []
    app.wait(lambda: app.status["span_hz"] == 250_000, "the new sample rate")
    wait_for(lambda: radio.center == FM_STATION - 12_500, "the radio to move closer")
    assert app.status["bandwidth_hz"] == 200_000, app.status
    check_audio(app, "FM at 250 kS/s")
    # Near the edge a narrow channel fits and a wide one does not: the radio moves.
    assert app.send("bandwidth", 50_000) == []
    assert app.send("frequency", FM_STATION + 70_000) == []
    assert app.status["center_hz"] == FM_STATION - 12_500, app.status
    assert app.send("bandwidth", 250_000) == [], "a wider channel was refused"
    assert app.status["center_hz"] == FM_STATION + 70_000, app.status
    assert app.send("bandwidth", 300_000), "300 kHz was accepted"
    assert app.send("frequency", FM_STATION) == []
    assert app.send("mode", "am") == []
    assert app.send("mode", "fm") == []
    assert app.status["bandwidth_hz"] == 150_000, app.status
    check_audio(app, "FM chosen at 250 kS/s")
    assert app.send("control", before, id="sample_rate") == []
    app.wait(lambda: app.status["span_hz"] == IQ_RATE, "the old sample rate")

    assert app.send("mode", "am") == []
    assert app.send("frequency", STATION) == []
    wait_for(lambda: radio.center == STATION - 100_000, "the radio to come back")
    assert app.status["bandwidth_hz"] == 10_000, app.status
    assert share(app.listen()[0], TONE) > 0.95, "AM after FM"
    app.sock.close()
    stop(process)

    # Started in FM from the command line.
    process = start_server(port := free_port(), "--freq", str(FM_STATION), "--mode", "fm")
    app = AppLink(port)
    check_audio(app, "--mode fm")
    app.sock.close()
    stop(process)


def check_sound(app, top):
    """The audio spectrum must have one peak, at TONE."""
    assert app.sound[0] == top and len(app.sound[1]) == 256, app.sound
    row = app.sound[1]
    strongest = max(range(256), key=row.__getitem__)
    assert abs((strongest + 0.5) * top / 256 - TONE) < top / 128, strongest
    assert row[200] < row[strongest] - 90, "no silence above the tone"  # 50 dB


def check_rds(start_server):
    print("9. RDS")
    process = start_server(port := free_port(), "--freq", str(FM_STATION), "--mode", "fm")
    app = AppLink(port)
    app.wait(lambda: app.status["controls"], "the radio's controls")
    before = app.control("sample_rate")["value"]
    low = next(i for i, name in enumerate(app.control("sample_rate")["options"])
               if name.startswith("250"))
    assert app.send("control", low, id="sample_rate") == []
    expected = {"pi": "F2A1", "name": "TEST FM", "text": "RDS all the wayé there", "type": 10,
                "type_name": "Pop music", "tp": True, "ta": False,
                "time": "2026-12-30T23:05+01:00"}
    app.wait(lambda: app.rds == expected, f"RDS, last {app.rds}")
    app.sound_rows = 0
    assert share(app.listen(settle=0)[0], TONE) > 0.95, "audio of a station with RDS"
    check_sound(app, 15_000)
    assert 18 <= app.sound_rows <= 22, f"{app.sound_rows} audio spectrum rows in a second"

    # An app that connects later is told at once.
    app.sock.close()
    app = AppLink(port)
    app.wait(lambda: app.rds is not None, "RDS for the new app")
    assert app.rds == expected, app.rds
    # Fine tuning keeps it; another frequency or mode does not.
    assert app.send("frequency", FM_STATION + 10_000) == []
    app.listen(0.5)
    assert app.rds == expected, app.rds
    assert app.send("frequency", FM_STATION + 200_000) == []
    app.wait(lambda: app.rds is None, "no RDS on another frequency")
    assert app.send("frequency", FM_STATION) == []
    app.wait(lambda: app.rds and app.rds["name"], "RDS again")
    assert app.send("mode", "am") == []
    app.wait(lambda: app.rds is None, "no RDS in AM")
    app.wait(lambda: app.sound[0] == 5_000, "the audio spectrum of AM")
    assert app.send("control", before, id="sample_rate") == []
    app.wait(lambda: app.status["span_hz"] == IQ_RATE, "the old sample rate")
    app.sock.close()
    stop(process)


def feed_network_source(port):
    """A second "radio": sends IQ to SDR++'s Network source, tuned 100 kHz below STATION."""
    samples = bytearray()
    for n in range(NETWORK_RATE // 100):
        at = n / NETWORK_RATE
        envelope = 13000 * (1 + 0.5 * math.sin(2 * math.pi * TONE * at))
        phase = 2 * math.pi * 100_000 * at
        samples += struct.pack("<hh", round(envelope * math.cos(phase)),
                               round(envelope * math.sin(phase)))
    server = socket.create_server(("127.0.0.1", port))

    def serve():
        while True:
            connection, _ = server.accept()
            due = time.monotonic()
            try:
                while True:
                    connection.sendall(samples)
                    due += 0.01
                    time.sleep(max(0.0, due - time.monotonic()))
            except OSError:
                pass

    threading.Thread(target=serve, daemon=True).start()


def check_source(start_server, network_port):
    print("10. choose another SDR")
    port = free_port()
    process = start_server(port)
    app = AppLink(port)
    app.wait(lambda: app.status["controls"], "the radio's controls")
    names = app.control("source")["options"]

    def selected():
        return names[int(app.control("source")["value"])]

    # One that delivers nothing: the server goes back by itself, 5 s later.
    assert selected() == "RTL-TCP", app.status
    app.post("control", names.index("Network"), id="source")
    app.wait(lambda: app.errors, "the reason")
    assert "No signal from Network" in app.errors[0], app.errors
    app.errors.clear()
    app.wait(lambda: selected() == "RTL-TCP", "the SDR before")
    assert share(app.listen()[0], TONE) > 0.95, "audio again"

    # One that works, and back.
    feed_network_source(network_port)
    assert app.send("control", names.index("Network"), id="source") == []
    app.wait(lambda: app.status["span_hz"] == NETWORK_RATE, "its sample rate")
    assert selected() == "Network", app.status
    assert share(app.listen()[0], TONE) > 0.95, "audio from the other SDR"
    assert app.send("control", names.index("RTL-TCP"), id="source") == []
    app.wait(lambda: app.status["span_hz"] == IQ_RATE, "the first sample rate")
    assert share(app.listen()[0], TONE) > 0.95, "audio from the first SDR"
    assert any(c["role"] == "rf_gain" for c in app.status["controls"]), app.status
    app.sock.close()
    stop(process)


def check_streaming(start_server, root):
    print("5. stream audio and spectrum to an app")
    port = free_port()
    wav = os.path.join(root, "streamed.wav")
    started = time.monotonic()
    process = start_server(port, "--out", wav)

    app, status = connect(port)
    expected = {
        "audio_rate": AUDIO_RATE, "fft_size": FFT_SIZE, "station_hz": STATION,
        "center_hz": STATION - 100_000, "span_hz": IQ_RATE, "bandwidth_hz": 10_000,
        "db_min": -140, "db_max": 0, "mode": "am", "squelch_db": None, "spectrum": True,
        "view_hz": None}
    assert {key: status[key] for key in expected} == expected, status
    audio, rows, received = bytearray(), [], 0
    while len(audio) < 3 * AUDIO_RATE * 2:
        kind, payload = read_message(app)
        received += 8 + len(payload)
        if kind == MSG_AUDIO:
            audio += payload
        elif kind == MSG_SPECTRUM:
            low, high, levels = spectrum_row(payload)
            assert len(levels) == FFT_SIZE, "spectrum size"
            assert (low, high) == (STATION - 100_000 - IQ_RATE / 2, STATION - 100_000 + IQ_RATE / 2)
            rows.append(payload)
    seconds = len(audio) / 2 / AUDIO_RATE
    purity, _ = check_tone([v / 32768 for v in struct.unpack("<%dh" % (len(audio) // 2), audio)])
    assert 15 * seconds <= len(rows) <= 25 * seconds, f"{len(rows)} rows in {seconds} s"
    frequency, level = peak(status, rows[-1])
    assert abs(frequency - STATION) <= 1.5 * BIN_HZ, f"spectrum peak at {frequency}"
    mbit = received * 8 / seconds / 1e6
    assert mbit < 2, f"{mbit:.2f} Mbit/s"
    print(f"   tone purity {purity:.4f}, {len(rows) / seconds:.0f} rows/s, "
          f"peak {frequency:.0f} Hz at {level:.0f} dB, {mbit:.2f} Mbit/s")

    print("6. a newer app takes over, then one stops reading")
    stalled, _ = connect(port)
    while app.recv(65536):  # ends when the server drops the first app
        pass
    app.close()
    time.sleep(2)  # "stalled" reads nothing meanwhile
    latest, _ = connect(port)
    began, got = time.monotonic(), 0
    while got < AUDIO_RATE * 2:
        kind, payload = read_message(latest)
        if kind == MSG_AUDIO:
            got += len(payload)
    assert time.monotonic() - began < 3, "audio is not arriving in real time"
    stalled.close()
    latest.close()
    elapsed = time.monotonic() - started
    stop(process)
    recorded = len(read_wav(wav)) / AUDIO_RATE
    assert recorded > elapsed - 2, f"the stream stalled: {recorded:.1f} s in {elapsed:.1f} s"


def check_view(start_server):
    print("12. look at a part of the spectrum")
    process = start_server(port := free_port())
    app = AppLink(port)
    app.wait(lambda: app.status["controls"], "the radio's controls")

    def level_at(row, hz):
        low, high, levels = spectrum_row(row)
        at = round((hz - low) / (high - low) * len(levels))
        return max(levels[at - 2:at + 3]) / 255 * 140 - 140

    # 50 kHz: the carrier and its two sidebands, 1 kHz away, stand apart.
    window = [STATION - 25_000, STATION + 25_000]
    assert app.send("view", window) == [] and app.status["view_hz"] == window, app.status
    _, rows, _ = app.listen()
    assert 18 <= len(rows) <= 22, f"{len(rows)} rows in a second"
    low, high, levels = spectrum_row(rows[-1])
    assert ([low, high], len(levels)) == (window, FFT_SIZE), (low, high, len(levels))
    assert abs(peak(app.status, rows[-1])[0] - STATION) <= 50_000 / FFT_SIZE
    carrier = level_at(rows[-1], STATION)
    for side in (STATION - TONE, STATION + TONE):
        assert carrier - 15 < level_at(rows[-1], side) < carrier, "sidebands"
        assert level_at(rows[-1], (side + STATION) / 2) < carrier - 30, "a gap between them"

    # The same as a list: the carrier, at its exact frequency, far above the noise.
    assert app.signals["hz"] == [STATION], app.signals
    assert app.signals["noise_db"] < -70 and abs(app.signals["top_db"] - carrier) < 2, app.signals

    # The radio goes where it receives most of the window, the station at its edge or not, and
    # stays where it is if that is good enough.
    received = app.status["span_hz"]
    for low, high, center in ((STATION - 1_000_000, STATION + 900_000, STATION - 100_000),
                              (STATION - 100_000, STATION + 1_800_000, STATION + received * 0.4 - 5_000)):
        assert app.send("view", [low, high]) == []
        assert abs(app.status["center_hz"] - center) < 1, app.status
        samples, rows, _ = app.listen()
        assert share(samples, TONE) > 0.95, "the station is still heard"
        assert abs(peak(app.status, rows[-1])[0] - STATION) <= 1.5 * (high - low) / FFT_SIZE
        assert app.signals["hz"] == [STATION], app.signals
    # A station beyond the window's end must be received too; back again, so is the window.
    assert app.send("frequency", STATION + 2_500_000) == []
    assert abs(app.status["center_hz"] - app.status["station_hz"]) < received * 0.41
    assert app.send("frequency", STATION + 800_000) == []
    assert app.status["center_hz"] - received / 2 < STATION - 80_000, app.status
    assert app.send("frequency", STATION) == []
    assert app.send("view", window) == []

    # Tuning far away moves the radio, not the window: nothing is received there now.
    assert app.send("frequency", 9_500_000) == []
    _, rows, _ = app.listen()
    assert rows and not any(spectrum_row(rows[-1])[2]), "levels where the radio does not listen"
    assert app.send("frequency", STATION) == []
    assert abs(peak(app.status, app.listen()[1][-1])[0] - STATION) <= 50_000 / FFT_SIZE

    # Rows never carry signals of the frequency before: each strong one is the station.
    assert app.send("view", [6_000_000, 11_000_000]) == []
    app.listen(0.2)
    for hz in (9_500_000, STATION, 9_500_000, STATION):
        app.post("frequency", hz)
        for row in app.listen(0.6, settle=0)[1]:
            hz, level = peak(app.status, row)
            assert level < -40 or abs(hz - STATION) < 5_000, f"a ghost at {hz:.0f} Hz, {level:.0f} dB"
    assert app.answered() == []

    for wrong in ([1, 2, 3], [STATION, STATION + 100], [STATION + 50_000, STATION], ["a", "b"], 5):
        assert app.send("view", wrong), f"view {wrong} was accepted"
    assert app.status["view_hz"] == [6_000_000, 11_000_000], app.status
    assert app.send("view", None) == [] and app.status["view_hz"] is None
    low, high, _ = spectrum_row(app.listen()[1][-1])
    assert (low, high) == (app.status["center_hz"] - IQ_RATE / 2, app.status["center_hz"] + IQ_RATE / 2)

    # The next app starts with everything.
    assert app.send("view", window) == []
    app.sock.close()
    app = AppLink(port)
    assert app.status["view_hz"] is None, app.status
    app.sock.close()
    stop(process)


def check_seek(start_server):
    print("11. search for the next station")
    process = start_server(port := free_port(), "--freq", "95000000", "--mode", "fm")
    app = AppLink(port)
    app.wait(lambda: app.status["controls"], "the radio's controls")
    assert (app.status["seeking"], app.status["found_hz"]) == (False, None), app.status

    def found():
        app.wait(lambda: not app.status["seeking"], "a station")
        return app.status["found_hz"]

    assert app.send("seek", True) == []
    assert app.status["seeking"], app.status
    assert found() == app.status["station_hz"] == FM_STATION, app.status
    assert share(app.listen()[0], TONE) > 0.95, "the sound of the station found"
    # Round the band to the same one; no sound meanwhile.
    assert app.send("seek", True) == []
    assert app.status["seeking"] and max(map(abs, app.listen(1.5)[0])) == 0, "sound while searching"
    # Stopped, it is back on the last station.
    assert app.send("seek", False) == []
    assert (app.status["seeking"], app.status["found_hz"]) == (False, None), app.status
    assert app.status["station_hz"] == FM_STATION, app.status
    assert share(app.listen()[0], TONE) > 0.95, "sound after stopping"
    # Tuning by hand ends the search where the hand puts it; a new mode does too.
    assert app.send("seek", True) == []
    assert app.send("frequency", FM_STATION + 1_000_000) == []
    assert not app.status["seeking"] and app.status["station_hz"] == FM_STATION + 1_000_000
    assert app.send("seek", True) == []
    assert app.send("mode", "am") == []
    assert not app.status["seeking"] and app.status["mode"] == "am"
    assert app.send("frequency", STATION + 50_000) == []
    assert app.send("seek", True) == []
    assert found() == STATION, app.status
    assert app.send("seek", 3), "a number was accepted"
    # An app that leaves during a search: the next one finds the station, not the search.
    assert app.send("seek", True) == []
    app.sock.close()
    app = AppLink(port)
    app.wait(lambda: not app.status["seeking"], "the end of the search")
    assert app.status["station_hz"] == STATION, app.status
    app.sock.close()
    stop(process)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("binary", help="path to vrsdr-server")
    parser.add_argument("--sdrpp", default=shutil.which("sdrpp"), help="SDR++ executable")
    args = parser.parse_args()
    if not args.sdrpp:
        sys.exit("sdrpp not found; pass --sdrpp PATH")
    binary = os.path.abspath(args.binary)

    radio = FakeRadio()
    port = free_port()
    with tempfile.TemporaryDirectory() as root:
        with open(os.path.join(root, "config.json"), "w") as f:
            json.dump({"source": "RTL-TCP"}, f)
        network_port = free_port()
        with open(os.path.join(root, "network_source_config.json"), "w") as f:
            json.dump({name: {"host": "127.0.0.1", "port": network_port, "samplerate": NETWORK_RATE,
                              "protocol": "TCP (Client)", "sampleType": "Int16"}
                       for name in ("Network Source", "Network")}, f)
        with open(os.path.join(root, "rtl_tcp_config.json"), "w") as f:
            json.dump({"host": "127.0.0.1", "port": radio.port, "sampleRate": IQ_RATE}, f)

        def run(*options):
            command = [binary, "--port", str(port), "--freq", str(STATION), *options]
            return subprocess.run(command, capture_output=True, text=True, timeout=40, cwd=root)

        print("1. no server: clear error")
        result = run("--seconds", "1", "--out", os.path.join(root, "none.wav"))
        assert result.returncode == 1 and "Cannot connect" in result.stderr, result.stderr

        result = run("--freq", "93", "--seconds", "1")
        assert result.returncode == 2 and "in Hz" in result.stderr, result.stderr

        log_path = os.path.join(root, "sdrpp.log")
        with open(log_path, "w") as log:
            server = subprocess.Popen(
                [args.sdrpp, "--server", "--addr", "127.0.0.1", "--port", str(port),
                 "--root", root], stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 20
            while not is_listening(port):
                assert server.poll() is None, "SDR++ Server exited at startup"
                assert time.monotonic() < deadline, "SDR++ Server did not start"
                time.sleep(0.1)

            print("2. record 3 s of an AM station")
            wav = os.path.join(root, "first.wav")
            result = run("--seconds", "3", "--out", wav)
            assert result.returncode == 0, result.stdout + result.stderr
            assert radio.center == STATION - 100_000, f"radio tuned to {radio.center}"
            samples = read_wav(wav)
            assert len(samples) == 3 * AUDIO_RATE, f"{len(samples)} samples"
            purity, peak = check_tone(samples)
            print(f"   tone purity {purity:.4f}, peak {peak:.2f}")

            print("3. reconnect, then stop with Ctrl+C")
            wav = os.path.join(root, "second.wav")
            process = subprocess.Popen(
                [binary, "--port", str(port), "--freq", str(STATION), "--out", wav],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            time.sleep(4)
            assert process.poll() is None, process.stderr.read()
            process.send_signal(signal.SIGINT)
            out, err = process.communicate(timeout=20)
            assert process.returncode == 0, out + err
            check_tone(read_wav(wav))  # also proves the header was completed

            print("4. second client: clear error")
            with socket.create_connection(("127.0.0.1", port)) as other:
                other.recv(64)  # the server has accepted this client
                result = run("--seconds", "1", "--out", os.path.join(root, "busy.wav"))
                assert result.returncode == 1 and "already has a client" in result.stderr, (
                    result.stdout + result.stderr)

            started = []

            def start_server(listen_port, *options):
                process = subprocess.Popen(
                    [binary, "--port", str(port), "--freq", str(STATION),
                     "--listen", str(listen_port), *options],
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=root)
                started.append(process)
                wait_until_listening(listen_port, process, "vrsdr-server")
                return process

            try:
                check_streaming(start_server, root)
                check_controls(start_server, radio)
                check_fm(start_server, radio)
                check_rds(start_server)
                check_source(start_server, network_port)
                check_seek(start_server)
                check_view(start_server)

                listen_port = free_port()
                result = run("--listen", str(listen_port), "--seconds", "1")
                assert result.returncode == 0, result.stdout + result.stderr
                assert not os.path.exists(os.path.join(root, "vrsdr.wav")), \
                    "--listen alone must not record"
                with socket.create_server(("0.0.0.0", listen_port)):
                    result = run("--listen", str(listen_port), "--seconds", "1")
                assert result.returncode == 1 and "Cannot listen" in result.stderr, result.stderr
            finally:
                for process in started:
                    process.kill()

            assert server.poll() is None, "SDR++ Server crashed during the test"
        except BaseException:
            with open(log_path) as log:
                print("--- SDR++ Server log ---\n" + log.read(), file=sys.stderr)
            raise
        finally:
            server.kill()
            server.wait()
    print("PASSED")


if __name__ == "__main__":
    main()
