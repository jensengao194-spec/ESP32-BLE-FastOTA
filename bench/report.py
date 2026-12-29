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


def check_v11(data):
    apps = load(data / "v1.1-app.csv")
    check(len(apps) == 7, apps)
    for item in apps:
        check_rate(item)
        check(item["trial_boot"] == "VALID" and item["usb_verify"] == "match", item)
        check(item["encoding"] == "XZ01" and 0 < int(item["wire_bytes"]) < int(item["target_bytes"]), item)
        check(0 < float(item["receive_finish_s"]) + float(item["finish_ready_s"]) <=
              float(item["begin_ready_s"]), item)
        check(int(item["first_last_us"]) + int(item["drain_us"]) + int(item["verify_commit_us"]) <=
              float(item["begin_ready_s"]) * 1e6, item)
    for target, link, count in [("embedded", "direct", 3), ("embedded", "RV01", 3), ("minimal", "RV01", 1)]:
        runs = [r for r in apps if (r["target"], r["link"]) == (target, link)]
        check(sorted(int(r["trial"]) for r in runs) == list(range(1, count + 1)), runs)
        check(len({(r["target_bytes"], r["wire_bytes"]) for r in runs}) == 1, runs)
        print("Single .bin", target, link, count, "median seconds", median(float(r["begin_ready_s"]) for r in runs))

    for profile in ("v1.1-generic", "v1.1-xmc-d"):
        path = data / (profile + ".csv")
        matrix(path)
        rows = load(path)
        check(len(rows) == 12, profile)
        for name in ("entropy", "code", "lookup", "update"):
            runs = [r for r in rows if r["workload"] == name]
            check(sorted(int(r["trial"]) for r in runs) == [1, 2, 3], runs)
        for r in rows:
            check(int(r["target_bytes"]) == 1894 * 1024 and int(r["max_packets_in_flight_receiver"]) <= 64, r)
            check(int(r["first_last_us"]) + int(r["verify_commit_us"]) <=
                  float(r["begin_ready_s"]) * 1e6, r)
    radio = load(data / "v1.1-radio.csv")
    check(len(radio) == 9, radio)
    for r in radio:
        seconds = check_rate(r)
        n, count, value = (int(r[k]) for k in ("rx_bytes", "rx_calls", "att_value_bytes"))
        check(n == 1894 * 1024 and count == (n + value - 1) // value and int(r["sequence_errors"]) == 0, r)
        check(abs((n - count) / seconds / 1000 - float(r["body_kB_s"])) <= .001, r)
    print("RAM-only median and peak kB/s", median(float(r["wire_kB_s"]) for r in radio),
          max(float(r["wire_kB_s"]) for r in radio))
    cases = load(data / "v1.1-watchdog.csv")
    check(len(cases) == 5, cases)
    for r in cases:
        check(int(r["task_wdt_resets"]) == (10 if r["scenario"] == "both stall" else 5), r)
        check(r["usb_verified"] == "match", r)
        if r["scenario"] == "rollback":
            check(r["initial_slot"] != r["active_slot"] and r["mode"] == "application", r)
            check(r["state_" + r["initial_slot"]] == "INVALID" and r["state_" + r["active_slot"]] == "VALID", r)
        else:
            check(r["mode"] == "FBL", r)
    print("Watchdog: five cases including both rollback directions and recovery")


def bf01(data):
    # Use complete cohorts, not the fastest trials or the average of rounded rates.
    rows = load(data / "ble-android-bf01.csv")
    controls = load(data / "ble-android-rc4-controls.csv")
    check(len(rows) == 25 and len(controls) == 2, "BF01 trial counts")
    for row in rows + controls:
        check(row["usb_readback"] == "match" and row["boot_record"] == "NEW", row)
        check(0 < int(row["wire_bytes"]) <= int(row["app_bytes"]), row)
        check(0 < int(row["receive_ack_ms"]) <= int(row["begin_ready_ms"])
              <= int(row["start_ready_ms"]) <= int(row["connect_ready_ms"]), row)
    selected = []
    for group in ("TX18-37.5-first", "TX18-37.5-repeat"):
        trials = [r for r in rows if r["group"] == group]
        check(sorted(int(r["run"]) for r in trials) == [1, 2, 3, 4, 5], group)
        for row in trials:
            check((row["app_bytes"], row["wire_bytes"]) == ("1987472", "1550184"), row)
            check(row["requested_dBm"] == "18" and row["observed_intervals_ms"].endswith("/37.5"), row)
            for rate, size, period in (("transfer_kB_s", "wire_bytes", "receive_ack_ms"),
                                       ("effective_wire_kB_s", "wire_bytes", "begin_ready_ms"),
                                       ("effective_app_kB_s", "app_bytes", "begin_ready_ms")):
                check(abs(int(row[size]) / int(row[period]) - float(row[rate])) < .001, row)
        selected.extend(trials)
    elapsed = [int(r["begin_ready_ms"]) for r in selected]
    app = sum(int(r["app_bytes"]) for r in selected)
    wire = sum(int(r["wire_bytes"]) for r in selected)
    rx = sum(int(r["receive_ack_ms"]) for r in selected)
    print(f"\nBF01 TX18, {len(selected)} full images, {sum(t < 11000 for t in elapsed)} under 11 s")
    print(f"Mean BEGIN to READY {sum(elapsed) / len(elapsed) / 1000:.4f} s, "
          f"effective {app / sum(elapsed):.2f} kB/s, best run {app / len(elapsed) / min(elapsed):.2f} kB/s")
    print(f"Compressed data phase {wire / rx:.2f} kB/s, BEGIN to READY {wire / sum(elapsed):.2f} kB/s")


def rc5(data):
    rows = load(data / "ble-android-rc5.csv")
    check(len(rows) == len({r["run"] for r in rows}) == 46, "RC5 trial count")
    for row in rows:
        check(row["guard_checks"] == "1/1" and row["usb_readback"] == "match"
              and row["boot_record"] == "NEW", row)
        check(0 < int(row["first_last_ms"]) <= int(row["receive_ack_ms"])
              <= int(row["begin_ready_ms"]) <= int(row["start_ready_ms"])
              <= int(row["connect_ready_ms"]), row)
        for field, size, period in (("transfer_kB_s", "wire_bytes", "receive_ack_ms"),
                                    ("effective_app_kB_s", "app_bytes", "begin_ready_ms")):
            check(abs(int(row[size]) / int(row[period]) - float(row[field])) < .001, row)
    final = [r for r in rows if r["group"] == "overlap"]
    check(len(final) == 10, "RC5 final runs")
    for prefix, app, wire in (("m", 676752, 344788), ("n", 1987472, 1550184)):
        trials = [r for r in final if int(r["app_bytes"]) == app]
        check(sorted(r["run"] for r in trials) == [prefix + str(i) for i in range(1, 6)], prefix)
        for r in trials:
            check(int(r["wire_bytes"]) == wire and int(r["erase_lead_ms"]) > 0
                  and int(r["decode_us"]) > 0 and int(r["fifo_bytes"]) == 81920, r)
        times = [int(r["begin_ready_ms"]) for r in trials]
        rx = sum(int(r["receive_ack_ms"]) for r in trials)
        print(f"RC5 TX18 {app} B, {len(times)} runs, mean {sum(times) / len(times) / 1000:.4f} s, "
              f"best {min(times) / 1000:.3f} s, data {wire * len(times) / rx:.2f} kB/s, "
              f"effective {app * len(times) / sum(times):.2f} kB/s")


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
    check_v11(args.data)
    bf01(args.data)
    rc5(args.data)
