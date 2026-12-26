#!/usr/bin/env python3
"""Delay from the logs of --bench-click and --bench-listen: latency.py click.log heard.log [clock1.log clock2.log]

The clock logs come from the computer that clicked (--bench-clock-ask). Leave them out when both ran on one computer.
"""
import statistics
import sys


def rows(path, kind):
    with open(path) as f:
        return [float(line.split(",")[1]) for line in f if line.startswith(kind + ",")]


if len(sys.argv) not in (3, 5):
    sys.exit(__doc__)
clicks, heard = rows(sys.argv[1], "click"), rows(sys.argv[2], "heard")
if len(sys.argv) == 5:
    clocks = [value for path in sys.argv[3:5] for value in rows(path, "offset")]
    if len(clocks) != 2:
        sys.exit("a clock log has no answer: measure again")
    clicks = [t + statistics.mean(clocks) for t in clicks]
delays = sorted((t - max(before)) / 1e6 for t in heard if (before := [c for c in clicks if -5e6 < t - c < 245e6]))
if not delays:
    sys.exit(f"no click matches: {len(clicks)} played, {len(heard)} heard")
print(f"{len(delays)} of {len(heard)} heard clicks matched. Delay in ms: median {statistics.median(delays):.2f}, "
      f"smallest {delays[0]:.2f}, 95 % below {delays[int(0.95 * (len(delays) - 1))]:.2f}, largest {delays[-1]:.2f}")
