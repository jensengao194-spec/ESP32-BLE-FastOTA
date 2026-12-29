#!/usr/bin/env python3
"""Model BF01 DATA cycles for 2M PHY in both directions, DLE 251, MTU 498.

Each write carries 494 wire bytes plus FT01 (1), ATT (3) and L2CAP (4).
Assume no MIC, no retries and only empty reverse packets. The last cycle
includes its inter-frame spacing. Nothing here estimates flash or CPU cost.
"""
import argparse


def cycles(wire_bytes):
    if wire_bytes <= 0:
        raise ValueError("wire_bytes must be positive")
    writes, tail = divmod(wire_bytes, 494)
    # At 2 Mbit/s a byte takes 4 us. Each direction has 11 bytes of framing.
    def exchange(n):
        return 4 * (11 + n + 11) + 2 * 150

    pdus = 2 * writes
    us = pdus * exchange(251)
    if tail:
        fragments, remainder = divmod(tail + 8, 251)
        pdus += fragments + bool(remainder)
        us += fragments * exchange(251)
        if remainder:
            us += exchange(remainder)
    return pdus, us


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wire_bytes", type=int, help="compressed DATA bytes without the 68-byte sidecar header")
    parser.add_argument("--interval-us", type=int, default=37500)
    parser.add_argument("--receive-ms", type=int, help="measured time from RECEIVE to full credit")
    args = parser.parse_args()
    if args.wire_bytes < 1 or args.interval_us < 7500 or args.interval_us > 4000000 or args.interval_us % 1250:
        parser.error("use a positive payload and a 7.5–4000 ms interval in 1.25 ms steps")
    if args.receive_ms is not None and args.receive_ms <= 0:
        parser.error("receive time must be positive")
    pdus, us = cycles(args.wire_bytes)
    full_us = cycles(494)[1] // 2
    per_event = args.interval_us // full_us
    rate = per_event * 247 * 1000 / args.interval_us
    print(f"{pdus} LL DATA PDUs, continuous ideal {us / 1e6:.6f} s")
    print(f"Fixed {args.interval_us / 1000:g} ms, {per_event} full exchanges per event, "
          f"{rate:.3f} kB/s, steady-state estimate {args.wire_bytes / rate / 1000:.3f} s")
    if args.receive_ms is not None:
        print(f"Measured {args.wire_bytes / args.receive_ms:.3f} kB/s, "
              f"{us / (args.receive_ms * 1000):.2%} of continuous ideal")


if __name__ == "__main__":
    main()
