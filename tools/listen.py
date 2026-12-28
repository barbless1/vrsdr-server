#!/usr/bin/env python3
"""Check vrsdr-server without the VR app: status on stderr, audio on stdout.

    python3 tools/listen.py --host 192.168.1.20 | aplay -f S16_LE -r 48000 -c 1
"""
import argparse
import socket
import struct
import sys
import time

MAGIC = 0x44535256
VERSION = 1
MSG_STATUS, MSG_AUDIO, MSG_SPECTRUM = 1, 2, 3
MODES = ("am", "usb", "lsb")


def read_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise EOFError("vrsdr-server closed the connection")
        data += chunk
    return bytes(data)


def read_message(sock):
    """Returns (type, payload) of the next message."""
    kind, length = struct.unpack("<II", read_exact(sock, 8))
    if length > 1 << 20:
        raise ValueError("this is not a vrsdr-server stream")
    return kind, read_exact(sock, length)


def parse_status(payload):
    if len(payload) < 56 or struct.unpack_from("<II", payload) != (MAGIC, VERSION):
        raise ValueError("this is not a compatible vrsdr-server")
    names = ("audio_rate", "fft_size", "station_hz", "center_hz", "span_hz",
             "bandwidth_hz", "db_min", "db_max", "mode")
    return dict(zip(names, struct.unpack_from("<2I3d3fI", payload, 8)))


def peak(status, row):
    """Frequency (Hz) and level (dB) of the strongest spectrum bin."""
    index = max(range(len(row)), key=row.__getitem__)
    frequency = status["center_hz"] + (index - len(row) / 2) * status["span_hz"] / len(row)
    level = status["db_min"] + row[index] / 255 * (status["db_max"] - status["db_min"])
    return frequency, level


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=5260)
    args = parser.parse_args()

    play = not sys.stdout.isatty()
    if not play:
        print("Audio is not written to a terminal; pipe into aplay to hear it.", file=sys.stderr)

    with socket.create_connection((args.host, args.port), timeout=10) as sock:
        status = None
        report_at = 0.0
        while True:
            kind, payload = read_message(sock)
            if kind == MSG_STATUS:
                status = parse_status(payload)
                print("Station %.0f Hz (%s), spectrum %.0f Hz around %.0f Hz" % (
                    status["station_hz"], MODES[status["mode"]], status["span_hz"],
                    status["center_hz"]), file=sys.stderr)
            elif kind == MSG_AUDIO and play:
                sys.stdout.buffer.write(payload)
                sys.stdout.buffer.flush()
            elif kind == MSG_SPECTRUM and status and time.monotonic() >= report_at:
                report_at = time.monotonic() + 1
                print("Strongest signal: %.0f Hz at %.0f dB" % peak(status, payload),
                      file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, BrokenPipeError):
        pass
    except (OSError, EOFError, ValueError) as error:
        sys.exit(f"Error: {error}")
