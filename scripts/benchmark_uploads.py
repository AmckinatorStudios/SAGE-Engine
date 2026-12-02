#!/usr/bin/env python3
"""Run the Vulkan upload verification/benchmark and retain raw samples + medians."""
import argparse
import csv
import datetime
import json
import math
import pathlib
import platform
import statistics
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=pathlib.Path)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    result = subprocess.run([str(args.executable.resolve())], capture_output=True,
                            encoding="utf-8", errors="replace", timeout=180)
    if result.returncode:
        print(result.stdout, end="")
        print(result.stderr, end="", file=sys.stderr)
        return result.returncode
    lines = result.stdout.splitlines()
    start = next(i for i, line in enumerate(lines) if line.startswith("mode,side,"))
    samples = list(csv.DictReader(lines[start:]))
    for sample in samples:
        for key in sample.keys() - {"mode"}:
            sample[key] = float(sample[key]) if key.endswith("_ms") else int(sample[key])
    summaries = []
    for side in sorted({row["side"] for row in samples}):
        group = {}
        for mode in ("separate", "batched"):
            rows = [r for r in samples if r["side"] == side and r["mode"] == mode]
            times = sorted(r["total_ms"] for r in rows)
            group[mode] = {
                "samples": len(rows), "textures": rows[0]["textures"],
                "median_ms": statistics.median(times),
                "p95_ms_nearest_rank": times[math.ceil(len(times) * 0.95) - 1],
                "submissions": rows[0]["submissions"],
                "median_wait_ms": statistics.median(r["wait_ms"] for r in rows),
            }
        reduction = 100 * (1 - group["batched"]["median_ms"] / group["separate"]["median_ms"])
        summaries.append({"side": side, **group, "median_time_reduction_percent": reduction})
        print(f"{side}x{side}: {group['separate']['median_ms']:.3f} -> "
              f"{group['batched']['median_ms']:.3f} ms ({reduction:.1f}% lower)")
    report = {
        "measured_at_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "platform": platform.platform(),
        "verification_and_device": lines[:start],
        "method": "CPU wall time: image allocation + staging allocation/write + copy + mip blits + shader barrier + queue wait; destruction excluded; one warmup per mode/size; 11 samples; alternating order; full RGBA8 mip chains",
        "summaries": summaries, "raw_samples": samples,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
