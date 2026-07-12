#!/usr/bin/env python3
"""Remora-protocol UDP test for W6300-EVB-Pico2 at 1 KHz."""

import socket
import struct
import time

HOST = "10.10.10.10"
PORT = 27181
JOINTS    = 6
VARIABLES = 4
BUF_SIZE  = 64

PRU_WRITE       = 0x77726974
PRU_ACKNOWLEDGE = 0x61636b6e

RX_FMT = "<i" + "i" * JOINTS + "f" * VARIABLES + "BIB" + "14x"
TX_FMT = "<i" + "i" * JOINTS + "f" * VARIABLES + "IH" + "14x"

assert struct.calcsize(RX_FMT) == BUF_SIZE
assert struct.calcsize(TX_FMT) == BUF_SIZE


def main():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(0.5)
    sock.bind(("", 0))

    print(f"Remora test -> {HOST}:{PORT} @ 1 KHz", flush=True)

    count      = 0
    lost       = 0
    mismatches = 0
    t_next     = time.perf_counter()

    try:
        while True:
            vals = [PRU_WRITE]
            for i in range(JOINTS):
                vals.append(1000 + i)
            for i in range(VARIABLES):
                vals.append(float(1000 + JOINTS + i))
            vals += [0x3F, count, 0]
            pkt = struct.pack(RX_FMT, *vals)

            sock.sendto(pkt, (HOST, PORT))
            t_send = time.perf_counter()

            try:
                data, _ = sock.recvfrom(BUF_SIZE + 64)
                rtt = (time.perf_counter() - t_send) * 1e3
            except socket.timeout:
                lost += 1
                print(f"[{count:6d}] TIMEOUT", flush=True)
                count += 1
                t_next += 0.001
                time.sleep(max(0, t_next - time.perf_counter()))
                continue

            r = struct.unpack(TX_FMT, data)
            hdr, fb, pv, inputs = r[0], r[1:7], r[7:11], r[11]

            assert hdr == PRU_ACKNOWLEDGE, f"bad hdr 0x{hdr:08x}"

            exp_cnt = count
            ok = True

            # Packet 0: first cycle has no previous data (all zeros) — skip validation
            if count > 0:
                for i in range(JOINTS):
                    exp = (1000 + i) + exp_cnt
                    if fb[i] != exp:
                        print(f"[{count:6d}] fb[{i}]={fb[i]} != {exp}", flush=True)
                        ok = False
                for i in range(VARIABLES):
                    exp = float(1000 + JOINTS + i)
                    if abs(pv[i] - exp) > 0.001:
                        print(f"[{count:6d}] pv[{i}]={pv[i]:.1f} != {exp:.1f}", flush=True)
                        ok = False
                if inputs != exp_cnt:
                    print(f"[{count:6d}] inputs={inputs} != {exp_cnt}", flush=True)
                    ok = False

            if not ok:
                mismatches += 1

            if count <= 5 or count % 500 == 0:
                tag = "FAIL" if not ok else " OK "
                print(f"[{count:6d}] {tag} rtt={rtt:.3f}ms fb[0]={fb[0]} inputs={inputs}",
                      flush=True)

            count += 1
            t_next += 0.001
            time.sleep(max(0, t_next - time.perf_counter()))

    except KeyboardInterrupt:
        pass

    sock.close()
    print(f"\n== sent={count} lost={lost} mismatch={mismatches} ==", flush=True)


if __name__ == "__main__":
    main()
