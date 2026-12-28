#!/usr/bin/env python3
"""End-to-end test: simulated radio -> SDR++ Server -> vrsdr-server -> WAV file.

The radio is a fake rtl_tcp server, so no SDR hardware is needed. SDR++ runs with
a temporary configuration directory and never touches your own settings.

    python3 tests/e2e_test.py build/vrsdr-server [--sdrpp /usr/local/bin/sdrpp]
"""
import argparse
import json
import math
import os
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

IQ_RATE = 2_048_000
STATION = 7_200_000          # Hz
TONE = 1000                  # Hz, AM modulation of the station
BLOCK = IQ_RATE // 100       # 10 ms: a whole number of cycles of any multiple of 100 Hz
AUDIO_RATE = 48_000


class FakeRadio:
    """Speaks just enough rtl_tcp to act as a radio receiving one AM station."""

    def __init__(self):
        self.server = socket.create_server(("127.0.0.1", 0))
        self.port = self.server.getsockname()[1]
        self.center = None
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
                    if command == 1:  # set frequency
                        self.center = value
        except OSError:
            pass

    def _block(self, center):
        if center not in self.blocks:
            offset = STATION - center
            samples = bytearray()
            for n in range(BLOCK):
                t = n / IQ_RATE
                envelope = 0.4 * (1 + 0.5 * math.sin(2 * math.pi * TONE * t))
                phase = 2 * math.pi * offset * t
                samples.append(round(128 + 127 * envelope * math.cos(phase)))
                samples.append(round(128 + 127 * envelope * math.sin(phase)))
            self.blocks[center] = bytes(samples)
        return self.blocks[center]

    def _stream(self, connection):
        try:
            connection.sendall(b"RTL0" + struct.pack(">II", 5, 29))
            while self.center is None:
                time.sleep(0.01)
            due = time.monotonic()
            while True:
                connection.sendall(self._block(self.center))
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
        with open(os.path.join(root, "rtl_tcp_config.json"), "w") as f:
            json.dump({"host": "127.0.0.1", "port": radio.port, "sampleRate": IQ_RATE}, f)

        def run(*options):
            command = [binary, "--port", str(port), "--freq", str(STATION), *options]
            return subprocess.run(command, capture_output=True, text=True, timeout=40)

        print("1. no server: clear error")
        result = run("--seconds", "1", "--out", os.path.join(root, "none.wav"))
        assert result.returncode == 1 and "Cannot connect" in result.stderr, result.stderr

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
