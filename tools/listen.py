#!/usr/bin/env python3
"""Check vrsdr-server without the VR app: status on stderr, audio on stdout.

    python3 tools/listen.py --host 192.168.1.20 | aplay -f S16_LE -r 48000 -c 1

--send changes a setting after connecting; it can be repeated:

    --send frequency=9700000 --send mode=usb --send squelch=-60 --send squelch=off
    --send spectrum=off --send rf_gain=30 --send agc=on --send bandwidth=6000
    --send seek=on    (tunes to the next station up the band)
"""
import argparse
import json
import socket
import struct
import sys
import time

VERSION = 5
MSG_STATUS, MSG_AUDIO, MSG_SPECTRUM, MSG_LEVEL, MSG_ERROR, MSG_RDS = 1, 2, 3, 4, 5, 6
MSG_AUDIO_SPECTRUM = 7
MSG_COMMAND = 1
SETTINGS = ("frequency", "mode", "bandwidth", "squelch", "spectrum", "seek")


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
    try:
        status = json.loads(payload)
    except ValueError:
        status = None
    if not isinstance(status, dict) or status.get("protocol") != VERSION:
        raise ValueError("this is not a compatible vrsdr-server")
    return status


def send_command(sock, command):
    """Sends one command, e.g. {"set": "mode", "value": "usb"}."""
    body = json.dumps(command).encode()
    sock.sendall(struct.pack("<II", MSG_COMMAND, len(body)) + body)


def command_from(text):
    """Turns "name=value" from the command line into a command."""
    name, _, value = text.partition("=")
    if value in ("on", "true"):
        value = True
    elif value in ("off", "false"):
        value = None if name == "squelch" else False
    else:
        try:
            value = float(value)
        except ValueError:
            pass
    if name in SETTINGS:
        return {"set": name, "value": value}
    return {"set": "control", "id": name, "value": value}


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
    parser.add_argument("--send", action="append", default=[], metavar="NAME=VALUE",
                        help="change a setting or radio control")
    args = parser.parse_args()

    play = not sys.stdout.isatty()
    if not play:
        print("Audio is not written to a terminal; pipe into aplay to hear it.", file=sys.stderr)

    with socket.create_connection((args.host, args.port), timeout=10) as sock:
        status = None
        level = None
        listed = False
        waiting = [command_from(text) for text in args.send]
        report_at = 0.0
        while True:
            kind, payload = read_message(sock)
            if kind == MSG_STATUS:
                status = parse_status(payload)
                print("Station %.0f Hz (%s), spectrum %.0f Hz around %.0f Hz, squelch %s" % (
                    status["station_hz"], status["mode"], status["span_hz"],
                    status["center_hz"], status["squelch_db"]), file=sys.stderr)
                # The radio's controls arrive just after connecting: wait for them.
                if status["controls"] and not listed:
                    listed = True
                    for c in status["controls"]:
                        print("  %-12s %-20s %s" % (c["role"] or "-", c["name"], c["value"]),
                              file=sys.stderr)
                    for command in waiting:
                        send_command(sock, command)
                    waiting = []
            elif kind == MSG_ERROR:
                print("Refused:", json.loads(payload)["error"], file=sys.stderr)
            elif kind == MSG_RDS:
                rds = json.loads(payload)
                if rds:
                    print("RDS: %(name)s | %(type_name)s | %(text)s | PI %(pi)s %(time)s" % rds
                          + (" | traffic" if rds["ta"] else ""), file=sys.stderr)
            elif kind == MSG_AUDIO and play:
                sys.stdout.buffer.write(payload)
                sys.stdout.buffer.flush()
            elif kind == MSG_LEVEL:
                level = struct.unpack_from("<f", payload)[0]
            elif kind == MSG_SPECTRUM and status and time.monotonic() >= report_at:
                report_at = time.monotonic() + 1
                print("Strongest signal: %.0f Hz at %.0f dB" % peak(status, payload)
                      + ("" if level is None else ", channel level %.0f dB" % level),
                      file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, BrokenPipeError):
        pass
    except (OSError, EOFError, ValueError) as error:
        sys.exit(f"Error: {error}")
