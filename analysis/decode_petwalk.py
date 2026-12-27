#!/usr/bin/env python3
"""Read Petwalk sigrok/PulseView captures, validate frames and export transactions.

Usage: python3 decode_petwalk.py --output transactions.csv capture1 capture2 ...
Requires numpy. The observed channels are D0 (requests) and D2 (responses).
Only reads files; never sends data to hardware.
"""
import argparse
import configparser
import csv
from pathlib import Path
import re
import zipfile
import numpy as np

def capture_edges(path, channels):
    masks = sum(1 << c for c in set(channels))
    with zipfile.ZipFile(path) as z:
        cfg = configparser.ConfigParser()
        cfg.read_string(z.read("metadata").decode())
        meta = cfg["device 1"]
        if int(meta["unitsize"]) != 1:
            raise ValueError("This decoder supports 1-byte logic samples only")
        m = re.fullmatch(r"([\d.]+)\s*(Hz|kHz|MHz)", meta["samplerate"], re.I)
        if not m:
            raise ValueError("Unsupported sample rate: " + meta["samplerate"])
        fs = float(m[1]) * {"hz": 1, "khz": 1000, "mhz": 1000000}[m[2].lower()]
        names = sorted((n for n in z.namelist() if n.startswith(meta["capturefile"] + "-")),
                       key=lambda n: int(n.rsplit("-", 1)[1]))
        offset = 0
        previous = initial = None
        edges = []
        for name in names:
            data = np.frombuffer(z.read(name), dtype=np.uint8) & masks
            if not len(data):
                continue
            if initial is None:
                initial = int(data[0])
            if previous is not None and previous != data[0]:
                edges.append((offset, int(data[0])))
            indices = np.flatnonzero(data[1:] != data[:-1]) + 1
            edges.extend(zip((indices + offset).tolist(), data[indices].tolist()))
            offset += len(data)
            previous = data[-1]
    if initial is None:
        raise ValueError("No logic samples found")
    return fs, initial, np.array(edges, dtype=np.int64).reshape(-1, 2), offset

def uart_decode(fs, initial, edges, samples, channel, baud):
    bit = fs / baud
    mask = 1 << channel
    states = np.r_[initial, edges[:, 1]] & mask
    changed = np.diff(states) != 0
    times = edges[changed, 0]
    levels = (states[1:][changed] != 0).astype(int)
    start_level = int(bool(initial & mask))
    def sample(t):
        idx = np.searchsorted(times, t, side="right") - 1
        return int(levels[idx]) if idx >= 0 else start_level
    last = -1
    decoded = []
    errors = 0
    for ts, level in zip(times, levels):
        if level or ts < last:
            continue
        if ts + 10 * bit > samples:
            break
        val = sum(sample(ts + (1.5 + k) * bit) << k for k in range(8))
        if not sample(ts + 9.5 * bit):
            errors += 1
        decoded.append((int(ts), val))
        last = ts + 9.9 * bit
    return decoded, errors

def split_frames(decoded, fs, gap_ms):
    groups = []
    for t, val in decoded:
        if not groups or t - groups[-1][-1][0] > gap_ms * fs / 1000:
            groups.append([])
        groups[-1].append((t, val))
    return [(g[0][0]/fs, bytes(v for _, v in g)) for g in groups]

def valid(frame):
    return len(frame) >= 3 and frame[1] + 3 == len(frame) and (sum(frame[:-1]) & 255) == frame[-1]

def run_capture(path, request_ch, response_ch, baud, gap_ms):
    fs, initial, edges, n = capture_edges(path, [request_ch, response_ch])
    timeline = []
    errors = 0
    for direction, ch in [("request", request_ch), ("response", response_ch)]:
        decoded, count = uart_decode(fs, initial, edges, n, ch, baud)
        errors += count
        timeline.extend((t, direction, b) for t, b in split_frames(decoded, fs, gap_ms))
    timeline.sort()
    packets = len(timeline)
    bad = sum(not valid(b) for _, _, b in timeline)
    rows = []
    i = 0
    while i < packets:
        t, direction, b = timeline[i]
        rt, r = None, b""
        if direction == "request" and i + 1 < packets:
            nt, nd, nb = timeline[i+1]
            if nd == "response" and b[0] == nb[0]:
                rt, r = nt, nb
                i += 1
        row = dict(capture=path.name, time_s=f"{t:.9f}", direction=direction,
                   command=f"{b[0]:02X}", packet=b.hex(" ").upper(),
                   packet_valid=valid(b),
                   response_time_s="" if rt is None else f"{rt:.9f}",
                   response=r.hex(" ").upper(),
                   response_valid="" if not r else valid(r),
                   turnaround_ms="" if rt is None else f"{(rt-t-len(b)*10/baud)*1000:.6f}")
        rows.append(row)
        i += 1
    print(f"{path.name}: {n/fs:.3f}s, {packets} packets, {bad} invalid, {errors} UART stop-bit errors, {sum(bool(r['response']) for r in rows)} pairs")
    return rows

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("captures", nargs="+", type=Path)
    parser.add_argument("--output", "-o", type=Path, default=Path("transactions.csv"))
    parser.add_argument("--request-channel", type=int, default=0)
    parser.add_argument("--response-channel", type=int, default=2)
    parser.add_argument("--baud", type=int, default=19200)
    parser.add_argument("--gap-ms", type=float, default=2)
    args = parser.parse_args()
    if not (0 <= args.request_channel <= 7 and 0 <= args.response_channel <= 7 and args.request_channel != args.response_channel):
        parser.error("Choose different channels between 0 and 7")
    if args.baud <= 0 or args.gap_ms <= 0:
        parser.error("Baud and gap must be positive")
    rows = []
    for path in args.captures:
        rows.extend(run_capture(path, args.request_channel, args.response_channel, args.baud, args.gap_ms))
    if not rows:
        raise SystemExit("No complete UART data decoded.")
    with args.output.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)

if __name__ == "__main__":
    main()
