#!/usr/bin/env python3
"""Send CanalGuard telemetry to a gateway and print each reply.

An independent implementation of the wire format in proto/canalguard_proto.h
(Python struct + zlib CRC-32), so it doubles as a cross-check of the C code.
Needs only the Python standard library.

    python tools/cg_probe.py 192.168.1.4 --distance 80 45 28
"""
import argparse
import socket
import struct
import time
import zlib

TELEMETRY = struct.Struct('<IBBHII7fBBHI')  # cg_telemetry_t, 52 bytes
COMMAND = struct.Struct('<IBBBBIIffII')     # cg_command_t, 32 bytes
MAGIC_TELEMETRY = 0x4D544743                # "CGTM"
MAGIC_COMMAND = 0x4D434743                  # "CGCM"
VERSION = 1
ALL_SENSORS_OK = 0x001F
RTT_NONE = 0xFFFF
LEVELS = ['HIJAU', 'KUNING', 'MERAH']
SOURCES = ['threshold', 'predictive', 'sensor-lost']


def telemetry(seq, node_id, distance_cm, uptime_ms):
    fields = (MAGIC_TELEMETRY, VERSION, node_id, ALL_SENSORS_OK, seq, uptime_ms,
              distance_cm, 28.0, 80.0, 1.0, 5000.0, 0.0, 12.4,  # distance, temp, hum, wind, lux, rain, battery
              0, 0, RTT_NONE, 0)                                # node_level, mode, last_rtt_ms, crc32
    body = TELEMETRY.pack(*fields)[:-4]
    return body + struct.pack('<I', zlib.crc32(body) & 0xFFFFFFFF)


def parse_command(data):
    if len(data) != COMMAND.size:
        raise ValueError(f'reply is {len(data)} bytes, want {COMMAND.size}')
    (magic, version, node_id, level, source, seq, ack_seq,
     rise, eta, decision_us, crc) = COMMAND.unpack(data)
    if magic != MAGIC_COMMAND or version != VERSION:
        raise ValueError('bad magic or version')
    if crc != zlib.crc32(data[:-4]) & 0xFFFFFFFF:
        raise ValueError('bad CRC')
    return dict(node_id=node_id, level=level, source=source, seq=seq, ack_seq=ack_seq,
                rise_cm_min=rise, eta_merah_s=eta, decision_us=decision_us)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('host')
    ap.add_argument('--port', type=int, default=5105)
    ap.add_argument('--node', type=int, default=9)
    ap.add_argument('--distance', type=float, nargs='+', default=[80.0, 45.0, 28.0])
    ap.add_argument('--timeout', type=float, default=1.0)
    args = ap.parse_args()
    if not 1 <= args.port <= 65535 or args.port == 5005:
        ap.error('Use the isolated test gateway on port 5105. Port 5005 is reserved for hardware.')
    if not 2 <= args.node <= 255:
        ap.error('Use a test node ID from 2 to 255.')

    assert TELEMETRY.size == 52 and COMMAND.size == 32
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(args.timeout)
    failures = 0
    for i, d in enumerate(args.distance, start=1):
        t0 = time.perf_counter()
        sock.sendto(telemetry(i, args.node, d, 5000 + i * 3000), (args.host, args.port))
        try:
            data, _ = sock.recvfrom(256)
            rtt_ms = (time.perf_counter() - t0) * 1000.0
            c = parse_command(data)
            ok = c['ack_seq'] == i and c['node_id'] == args.node
            failures += not ok
            print(f"seq {i}: {d:6.1f} cm -> {LEVELS[c['level']]:<6} ({SOURCES[c['source']]}), "
                  f"decision {c['decision_us']} us, round trip {rtt_ms:.1f} ms{'' if ok else '  WRONG ACK'}")
        except (socket.timeout, ValueError) as e:
            failures += 1
            print(f'seq {i}: {d:6.1f} cm -> no valid reply ({e})')
    raise SystemExit(1 if failures else 0)


if __name__ == '__main__':
    main()
