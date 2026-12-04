#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
"""Повтор большого IPC-теста на Linux с замерами и конкуренцией за CPU."""
import argparse
import json
import os
from pathlib import Path
import platform
import resource
import subprocess
import sys
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--load", type=int, default=0,
                        help="число конкурентов на одном CPU (Linux)")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.runs < 1 or args.load < 0:
        parser.error("--runs must be positive; --load must be nonnegative")
    if args.load and not hasattr(os, "sched_setaffinity"):
        parser.error("--load requires Linux CPU affinity")
    binary = args.binary.resolve(strict=True)
    args.output.mkdir(parents=True, exist_ok=True)
    command = [str(binary), "--test-case=plugin process IO: full escaped*",
               "--duration", "--no-colors"]
    cpu = None
    competitors = []
    results = []
    try:
        if args.load:
            cpu = min(os.sched_getaffinity(0))
            os.sched_setaffinity(0, {cpu})
            for _ in range(args.load):
                competitors.append(subprocess.Popen([sys.executable, "-c", "while True: pass"]))
        for attempt in range(args.runs):
            usage = resource.getrusage(resource.RUSAGE_CHILDREN)
            start = time.monotonic()
            with (args.output / f"run-{attempt + 1}.log").open("w") as log:
                process = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=False)
            after = resource.getrusage(resource.RUSAGE_CHILDREN)
            result = {"run": attempt + 1, "exit": process.returncode,
                      "wall_seconds": time.monotonic() - start,
                      "cpu_seconds": after.ru_utime + after.ru_stime - usage.ru_utime - usage.ru_stime}
            results.append(result)
            print(json.dumps(result), flush=True)
    finally:
        for process in competitors:
            process.terminate()
        for process in competitors:
            process.wait()
    report = {"command": command, "platform": platform.platform(), "cpu": cpu,
              "competitors": args.load, "runs": results}
    (args.output / "summary.json").write_text(json.dumps(report, indent=2) + "\n")
    return int(any(result["exit"] != 0 for result in results))


if __name__ == "__main__":
    sys.exit(main())
