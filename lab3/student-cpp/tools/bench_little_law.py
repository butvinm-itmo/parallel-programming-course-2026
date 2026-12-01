#!/usr/bin/env python3
"""Measure get() and compare Little's law with blocking harness results.

Start the airline mock and run student-cpp/build.sh before using this tool.
"""

import argparse
import csv
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory


LAB = Path(__file__).resolve().parents[2]
CPP = LAB / "student-cpp"


def measure_get(port, samples):
    flags = ["-std=c++20", "-O2", "-pthread", "-I", CPP / "src"]
    if shutil.which("brew"):
        boost = subprocess.run(["brew", "--prefix", "boost"], capture_output=True, text=True)
        if boost.returncode == 0:
            include = Path(boost.stdout.strip()) / "include"
            if (include / "boost/asio.hpp").is_file():
                flags.extend(("-isystem", include))

    with TemporaryDirectory() as directory:
        binary = Path(directory) / "bench_little_law"
        subprocess.run(
            [os.environ.get("CXX", "c++"), *flags, CPP / "tools/bench_little_law.cpp",
             CPP / "src/airline_client.cpp", CPP / "src/schedule.cpp", "-o", binary],
            check=True,
        )
        output = subprocess.check_output(
            [binary, LAB / "data", str(port), str(samples)], text=True, timeout=30 + samples
        )
    [result] = csv.DictReader(output.splitlines())
    return float(result["mean_get_ms"]), float(result["keys_per_search"]), int(result["ok"])


def measure(port, pool, rate, seconds, warmup):
    impl = "blocking" if pool is not None else "async"
    command = [
        CPP / "run.sh", "--impl", impl, "--port", str(port), "--rate", str(rate),
        "--seconds", str(seconds), "--warmup", str(warmup),
    ]
    if pool is not None:
        command.extend(("--opt", f"pool={pool}"))
    output = subprocess.check_output(command, text=True, timeout=seconds + warmup + 30)
    print(output, end="", flush=True)
    [row] = [line.split() for line in output.splitlines() if line.endswith(("HOLDS", "fails"))]
    return {
        **({"pool": pool} if pool is not None else {}),
        "search_rate": rate,
        "searches": int(row[1]),
        "requests_per_search": float(row[11]),
        "price_requests_per_second": float(row[11]) * int(row[1]) / seconds,
        "p99_ms": float(row[3]),
        "late_pct": float(row[5]),
        "answered_pct": float(row[7]),
        "wrong": int(row[8]),
        "orphans": int(row[9]),
        "limit": int(row[10]),
        "result": row[-1],
    }


def measure_rates(port, pool, rates, seconds, warmup):
    rows = []
    for rate in rates:
        row = measure(port, pool, rate, seconds, warmup)
        rows.append(row)
        if row["result"] == "fails":
            break
    return rows


def write_csv(path, rows):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, fieldnames=rows[0].keys(), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=7700)
    parser.add_argument("--pools", type=int, nargs="+", default=[100, 200])
    parser.add_argument("--rates", type=int, nargs="+", default=[25, 30, 35, 45, 60, 75])
    parser.add_argument("--samples", type=int, default=256)
    parser.add_argument("--seconds", type=int, default=20)
    parser.add_argument("--warmup", type=int, default=5)
    parser.add_argument("--output", type=Path, default=LAB / "data" / "stage2" / "little-law.csv")
    parser.add_argument("--async-output", type=Path, help="also measure async on the same rates")
    args = parser.parse_args()
    if min(args.seconds, args.samples, *args.pools, *args.rates) <= 0 or args.warmup < 0:
        parser.error("rates, pools, samples and measurement duration must be positive; warm-up may be zero")
    if args.rates != sorted(set(args.rates)):
        parser.error("rates must increase")

    mean_ms, keys, ok = measure_get(args.port, args.samples)
    print(f"Calibration: {mean_ms:.2f} ms per get() over {args.samples} samples ({ok} OK), "
          f"{keys:.2f} unique keys per search.", flush=True)
    rows = []
    summary = []
    for pool in args.pools:
        pool_rows = measure_rates(args.port, pool, args.rates, args.seconds, args.warmup)
        rows.extend(pool_rows)
        passed = next((row["search_rate"] for row in reversed(pool_rows) if row["result"] == "HOLDS"), None)
        failed = next((row["search_rate"] for row in pool_rows if row["result"] == "fails"), None)
        summary.append((pool, passed, failed))

    reference = next(row for row in rows if row["pool"] == max(args.pools) and row["search_rate"] == args.rates[0])
    attempts = reference["requests_per_search"]
    if attempts <= 0:
        raise RuntimeError("no price requests in the reference measurement")
    work = attempts * mean_ms / 1000
    print(f"Reference: {attempts:.1f} actual requests per search at {reference['search_rate']} searches/s "
          f"with pool={reference['pool']}, including retries.")
    for row in rows:
        row.update(
            calibration_samples=args.samples,
            calibration_ok=ok,
            mean_get_ms=mean_ms,
            keys_per_search=keys,
            reference_requests_per_search=attempts,
            estimated_busy_workers=row["price_requests_per_second"] * mean_ms / 1000,
            estimated_searches_per_second=row["pool"] / work,
            estimated_price_requests_per_second=row["pool"] * 1000 / mean_ms,
        )

    write_csv(args.output, rows)

    print("pool  estimated searches/s  last HOLDS  first fails")
    for pool, passed, failed in summary:
        print(f"{pool:4} {pool / work:21.1f} {str(passed or '-'):>11} {str(failed or '-'):>12}")
    print(args.output)
    if args.async_output:
        async_rows = measure_rates(args.port, None, args.rates, args.seconds, args.warmup)
        write_csv(args.async_output, async_rows)
        print(args.async_output)


if __name__ == "__main__":
    main()
