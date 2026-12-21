#!/usr/bin/env python3
"""Check exported device measurements and summarize like-for-like trials."""
import argparse
import csv
from collections import defaultdict
from pathlib import Path
from statistics import median

HERE = Path(__file__).resolve().parent


def check(condition, row):
    if not condition:
        raise ValueError(f"Inconsistent trial: {row}")


def load(path):
    with path.open(encoding="utf-8", newline="") as source:
        rows = list(csv.DictReader(source))
    if not rows:
        raise ValueError(f"Empty dataset {path}")
    return rows


def check_rate(r):
    duration = int(r["first_last_us"]) / 1e6
    wire = int(r.get("wire_bytes", r.get("rx_bytes", 0)))
    check(wire > 0 and duration > 0 and abs(wire / duration / 1000 - float(r["wire_kB_s"])) <= .001, r)
    return duration


def summary(path, field):
    groups = defaultdict(list)
    for r in load(path):
        check_rate(r)
        if field == "build":
            check(r["trial_boot"] == "VALID" and r["usb_verify"] == "match", r)
        groups[r[field]].append(float(r["wire_kB_s"]))
    print(f"\n{path.stem} / group, n, lowest and highest wire rates in kB/s")
    for key, rates in groups.items():
        print(key, len(rates), min(rates), max(rates))


def matrix(path):
    groups = defaultdict(list)
    for r in load(path):
        wire, target = int(r["wire_bytes"]), int(r["target_bytes"])
        ready, rx = float(r["begin_ready_s"]), float(r["receive_ready_s"])
        duration = check_rate(r)
        check(0 < wire <= 0x1f0000 and 0 < target <= 0x1f0000, r)
        check(0 < duration <= rx <= ready and r["trial_boot"] == "VALID" and r["usb_verify"] == "match", r)
        check(r["encoding"] != "RAW" or wire == target, r)
        check(r["profile"] == path.stem, r)
        key = (target // 1024, r["workload"], r["inactive_before"], r["encoding"], wire)
        groups[key].append(r)
    print(f"\n{path.stem} / KiB, target, previously in slot, encoding, wire bytes, n, min/median/max seconds")
    for key, rows in groups.items():
        check(len({int(r["trial"]) for r in rows}) == len(rows) and min(int(r["trial"]) for r in rows) > 0, rows)
        seconds = [float(r["begin_ready_s"]) for r in rows]
        print(*key, len(rows), f"{min(seconds):.3f}/{median(seconds):.4f}/{max(seconds):.3f}")


def chain(path):
    groups = defaultdict(list)
    entries = load(path)
    previous = 0
    for i, r in enumerate(entries, 1):
        check(int(r["step"]) == i and int(r["from_slot"]) == previous, r)
        previous = 1 - previous
        check(int(r["to_slot"]) == previous and r["result"] == "VALID", r)
        check(0 < float(r["receive_ready_s"]) <= float(r["begin_ready_s"])
              < float(r["begin_valid_s"]) <= float(r["cli_launch_valid_s"]), r)
        groups[int(r["target_bytes"]) // 1024, r["encoding"], r["link"]].append(r)
    print(f"\n{path.stem} / {len(entries)} consecutive VALID boots, "
          f"{sum(int(r['retries_before_begin']) for r in entries)} pre-BEGIN retries")
    print("KiB, encoding, link, n, median BEGIN to READY, BEGIN to VALID, CLI launch to VALID (seconds)")
    for key, rows in groups.items():
        print(*key, len(rows), *(f"{median(float(r[k]) for r in rows):.4f}" for k in
                                 ("begin_ready_s", "begin_valid_s", "cli_launch_valid_s")))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, default=HERE / "results")
    args = parser.parse_args()
    for name in ("generic", "xmc-d", "slot-limit", "release-generic", "release-xmc-d"):
        matrix(args.data / (name + ".csv"))
    for name in ("alternating", "continuous"):
        chain(args.data / (name + ".csv"))
    dedicated = load(args.data / "dedicated.csv")
    check([r["to_slot"] for r in dedicated] == ["B", "A"], dedicated)
    for row in dedicated:
        limit = 0x390000 if row["to_slot"] == "B" else 0x1d0000
        check(int(row["offset"], 16) + int(row["target_bytes"]) <= limit, row)
        check(row["trial_boot"] == "VALID" and row["usb_target"] == row["usb_loader"] == "match", row)
    print(f"\ndedicated / {len(dedicated)} VALID boots with application and TEST readback")
    summary(args.data / "radio.csv", "series")
    summary(args.data / "experiments.csv", "build")
