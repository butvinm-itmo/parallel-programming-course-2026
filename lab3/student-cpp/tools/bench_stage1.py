#!/usr/bin/env python3
"""Measure Stage 1 and capture one macOS sample profile per mode."""

import argparse
import csv
import json
import os
from pathlib import Path
import platform
import random
import re
from statistics import median
import subprocess
from tempfile import TemporaryDirectory
from time import monotonic, sleep


LAB = Path(__file__).resolve().parents[2]
DATA = LAB / "data"
STAGE1 = DATA / "stage1"
MODES = ("chunks", "round-robin", "dynamic", "pending")
SPEEDUP_MODES = [*((mode, 1) for mode in MODES), ("pending", 8), ("pending", 16)]
QUERIES = (1, 2, 6, 11)
CHUNK_SIZES = (1, 2, 4, 8, 16)
CONFIG_ORDER_SEED = 42
HEADER = re.compile(r"^Q(\d+) (.+?)(?: ms=(\d+))?$")
WORKER_TIME = re.compile(r"^worker_cpu_ms Q(\d+) (\d+) ([\d.e+-]+)$")
FLAGS = ["-std=c++20", "-O2", "-g", "-Wall", "-Wextra", "-pthread"]


def compile_stage1(binary):
    compiler = os.environ.get("CXX", "c++")
    sources = [LAB / "student-cpp" / "src" / name for name in ("stage1.cpp", "schedule.cpp")]
    subprocess.run([compiler, *FLAGS, *sources, "-o", binary], check=True)
    return subprocess.check_output([compiler, "--version"], text=True).splitlines()[0]


def mode_args(mode, threads, chunk_size):
    if mode == "sequential":
        return ["sequential"]
    if mode == "pending":
        return ["parallel-by-pending", str(threads), str(chunk_size)]
    args = ["parallel-by-first-flight", str(threads), mode]
    if mode == "dynamic":
        args.append(str(chunk_size))
    return args


def write_queries(path, query_ids, repeats):
    queries = (DATA / "queries.txt").read_text(encoding="utf-8").splitlines()
    selected = [queries[i - 1] for i in query_ids]
    path.write_text("\n".join(selected * repeats) + "\n", encoding="utf-8")


def parse_results(text):
    results = {}
    for line in text.splitlines():
        header = HEADER.fullmatch(line)
        if header:
            ordinal, summary, elapsed = header.groups()
            key = int(ordinal)
            results[key] = (int(elapsed) if elapsed is not None else None, [summary.split()])
        elif line.strip():
            results[key][1].append(line.split())
    return results


def run_queries(binary, query_file, args, query_ids, repeats, reference):
    process = subprocess.run(
        [binary, DATA / "schedule.bin", query_file, *args],
        capture_output=True,
        text=True,
        timeout=180,
    )
    if process.returncode:
        raise RuntimeError(process.stderr.strip())
    results = parse_results(process.stdout)
    if len(results) != len(query_ids) * repeats:
        raise RuntimeError(f"{args}: unexpected number of results")
    for ordinal, (elapsed, actual) in results.items():
        query = query_ids[(ordinal - 1) % len(query_ids)]
        if elapsed is None or actual != reference[query][1]:
            raise RuntimeError(f"{args}: result differs from expected for Q{query}")
    return results, process.stderr


def write_csv(path, columns, rows):
    with path.open("w", encoding="utf-8", newline="") as destination:
        writer = csv.writer(destination)
        writer.writerow(columns)
        writer.writerows(rows)


def available_cpus():
    if hasattr(os, "sched_getaffinity"):
        return len(os.sched_getaffinity(0))
    return os.cpu_count() or 1


def thread_counts(cpus):
    counts = []
    count = 1
    while count < cpus:
        counts.append(count)
        count *= 2
    return [*counts, cpus, 2 * cpus]


def measure(binary, temp, output, cpus, warmups, runs, compiler):
    reference = parse_results((DATA / "expected-stage1.txt").read_text(encoding="utf-8"))
    configs = [("speedup", "sequential", 1, 1)]
    configs.extend(("speedup", mode, threads, size) for mode, size in SPEEDUP_MODES for threads in thread_counts(cpus))
    configs.extend(("chunk-size", "dynamic", cpus, size) for size in CHUNK_SIZES if size != 1)
    random.Random(CONFIG_ORDER_SEED).shuffle(configs)

    timings = []
    queries = temp / "bench-queries.txt"
    repeats = warmups + runs
    for experiment, mode, threads, chunk in configs:
        query_ids = QUERIES if experiment == "speedup" else (1,)
        write_queries(queries, query_ids, repeats)
        results, _ = run_queries(binary, queries, mode_args(mode, threads, chunk), query_ids, repeats, reference)
        medians = []
        for offset, query in enumerate(query_ids):
            samples = [results[run * len(query_ids) + offset + 1][0] for run in range(warmups, repeats)]
            medians.append(f"Q{query}={median(samples):g} ms")
            for run, elapsed in enumerate(samples, 1):
                timings.append((experiment, mode, threads, chunk, query, run, elapsed))
        print(f"{mode:11} threads={threads:2} chunk={chunk:2}  {', '.join(medians)}", flush=True)

    write_csv(output / "timings.csv", ("experiment", "mode", "threads", "chunk_size", "query", "run", "ms"), timings)

    q1_at_p = {config: [] for config in SPEEDUP_MODES}
    for experiment, mode, threads, size, query, _, elapsed in timings:
        if experiment == "speedup" and threads == cpus and query == 1 and (mode, size) in q1_at_p:
            q1_at_p[mode, size].append(elapsed)
    fastest = min(q1_at_p, key=lambda config: median(q1_at_p[config]))

    worker_rows = []
    write_queries(queries, (1,), repeats)
    for mode, size in SPEEDUP_MODES:
        args = [*mode_args(mode, cpus, size), "--worker-times"]
        results, diagnostics = run_queries(binary, queries, args, (1,), repeats, reference)
        records = {}
        for line in diagnostics.splitlines():
            match = WORKER_TIME.fullmatch(line)
            if match:
                ordinal, worker, cpu_ms = match.groups()
                records.setdefault(int(ordinal), {})[int(worker)] = float(cpu_ms)
        if set(records) != set(results):
            raise RuntimeError(f"{args}: missing worker timings")
        for ordinal in range(warmups + 1, repeats + 1):
            for worker, cpu_ms in sorted(records[ordinal].items()):
                worker_rows.append((mode, size, cpus, 1, ordinal - warmups, worker, cpu_ms, results[ordinal][0]))

    write_csv(output / "workers.csv", ("mode", "chunk_size", "threads", "query", "run", "worker", "cpu_ms", "wall_ms"), worker_rows)
    metadata = {
        "platform": platform.platform(),
        "cpu": cpu_name(),
        "logical_cpus": cpus,
        "thread_counts": thread_counts(cpus),
        "queries": QUERIES,
        "warmups_per_configuration": warmups,
        "runs_per_configuration": runs,
        "configuration_order_seed": CONFIG_ORDER_SEED,
        "compiler": compiler,
        "flags": FLAGS,
        "fastest_q1_at_p": {"mode": fastest[0], "chunk_size": fastest[1]},
        "speedup_modes": SPEEDUP_MODES,
    }
    (output / "metadata.json").write_text(json.dumps(metadata, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Q1 at {cpus} threads: {fastest[0]} with chunk size {fastest[1]} has the lowest median.", flush=True)


def measure_branches(binary, temp, output, cpus, warmups, runs):
    reference = parse_results((DATA / "expected-stage1.txt").read_text(encoding="utf-8"))
    queries = temp / "branch-queries.txt"
    repeats = warmups + runs
    write_queries(queries, (1,), repeats)
    rows = []
    flight_ids = None
    for threads in dict.fromkeys((1, cpus)):
        args = [*mode_args("dynamic", threads, 1), "--branch-times"]
        results, diagnostics = run_queries(binary, queries, args, (1,), repeats, reference)
        seen = {ordinal: set() for ordinal in results}
        for line in diagnostics.splitlines():
            if not line.startswith("branch_times "):
                continue
            _, query, worker, flight_id, begin, end, cpu = line.split()
            ordinal = int(query[1:])
            flight_id = int(flight_id)
            begin, end, cpu = map(float, (begin, end, cpu))
            if flight_id in seen[ordinal] or not 0 <= cpu <= end - begin + 0.002:
                raise RuntimeError(f"invalid branch timing: {line}")
            seen[ordinal].add(flight_id)
            run = ordinal - warmups
            if run > 0:
                rows.append((threads, run, int(worker), flight_id, begin, end, cpu, results[ordinal][0]))
        if flight_ids is None:
            flight_ids = seen[1]
        if not flight_ids or any(ids != flight_ids for ids in seen.values()):
            raise RuntimeError(f"{threads} threads did not trace the same branches in every run")
        print(f"Q1: {len(flight_ids)} branches, {runs} measured runs at {threads} threads.", flush=True)

    write_csv(
        output / "branches-q1.csv",
        ("threads", "run", "worker", "flight_id", "begin_ms", "end_ms", "cpu_ms", "query_ms"),
        rows,
    )


def measure_pending_chunks(binary, temp, output, cpus, warmups, runs):
    reference = parse_results((DATA / "expected-stage1.txt").read_text(encoding="utf-8"))
    queries = temp / "pending-queries.txt"
    repeats = warmups + runs
    write_queries(queries, QUERIES, repeats)
    configs = [("dynamic", 1), *(("pending", size) for size in CHUNK_SIZES)]
    random.Random(CONFIG_ORDER_SEED).shuffle(configs)

    rows = []
    for mode, size in configs:
        results, _ = run_queries(binary, queries, mode_args(mode, cpus, size), QUERIES, repeats, reference)
        for offset, query in enumerate(QUERIES, 1):
            elapsed = [results[run * len(QUERIES) + offset][0] for run in range(warmups, repeats)]
            rows.extend((mode, cpus, size, query, run, ms) for run, ms in enumerate(elapsed, 1))
            print(f"{mode} {size:2} Q{query}: {median(elapsed):g} ms", flush=True)

    write_csv(output / "pending-chunks.csv", ("mode", "threads", "chunk_size", "query", "run", "ms"), rows)


def cpu_name():
    if platform.system() == "Darwin":
        return subprocess.check_output(["sysctl", "-n", "machdep.cpu.brand_string"], text=True).strip()
    return platform.processor() or platform.machine()


def wait_for_warmup(process, stdout, diagnostics):
    deadline = monotonic() + 60
    with stdout.open(encoding="utf-8") as reader:
        while monotonic() < deadline:
            line = reader.readline()
            if line.startswith("Q2 "):
                return
            if not line:
                if process.poll() is not None:
                    raise RuntimeError(diagnostics.read_text(encoding="utf-8"))
                sleep(0.02)
    raise TimeoutError("stage1 did not finish two warm-up searches")


def profile(binary, temp, output, cpus, seconds):
    profiles = output / "profiles"
    profiles.mkdir(exist_ok=True)
    queries = temp / "profile-queries.txt"
    write_queries(queries, (1,), 256)
    stdout = temp / "profile.stdout"
    diagnostics = temp / "profile.stderr"
    for mode in ("sequential", *MODES):
        args = mode_args(mode, cpus, 1)
        report = profiles / f"{mode}.txt"
        with stdout.open("w") as out, diagnostics.open("w") as err:
            process = subprocess.Popen([binary, DATA / "schedule.bin", queries, *args], stdout=out, stderr=err)
            try:
                wait_for_warmup(process, stdout, diagnostics)
                subprocess.run(
                    ["sample", str(process.pid), str(seconds), "1", "-file", report],
                    check=True,
                    timeout=seconds + 30,
                )
            finally:
                if process.poll() is None:
                    process.terminate()
                process.wait()
        contents = report.read_text(encoding="utf-8")
        contents = contents.replace(str(temp), "<temporary build>").replace(str(LAB), "<lab3>")
        report.write_text(contents, encoding="utf-8")
        print(f"Q1 profile: {mode}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = ("all", "measure", "profile", "branches", "pending-chunks")
    parser.add_argument("action", choices=actions, nargs="?", default="all")
    parser.add_argument("--output", type=Path, default=STAGE1)
    parser.add_argument("--cpus", type=int, default=available_cpus())
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--warmups", type=int, default=2)
    parser.add_argument("--profile-seconds", type=int, default=3)
    args = parser.parse_args()
    if min(args.cpus, args.runs, args.profile_seconds) < 1 or args.warmups < 0:
        parser.error("CPU count, run count and profile duration must be positive. Warm-ups may be zero.")
    if args.action in ("all", "profile") and platform.system() != "Darwin":
        parser.error("profiling uses macOS sample; select measure on other systems")
    args.output.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="lab3-stage1-") as directory:
        temp = Path(directory)
        binary = temp / "stage1"
        compiler = compile_stage1(binary)
        if args.action in ("all", "measure"):
            measure(binary, temp, args.output, args.cpus, args.warmups, args.runs, compiler)
        if args.action in ("all", "profile"):
            profile(binary, temp, args.output, args.cpus, args.profile_seconds)
        if args.action == "branches":
            measure_branches(binary, temp, args.output, args.cpus, args.warmups, args.runs)
        if args.action == "pending-chunks":
            measure_pending_chunks(binary, temp, args.output, args.cpus, args.warmups, args.runs)


if __name__ == "__main__":
    main()
