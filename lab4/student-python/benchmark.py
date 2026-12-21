"""Measure complete harness runs and plot the two lab figures."""

import csv
import re
import subprocess
from pathlib import Path
from statistics import mean
from time import perf_counter

import matplotlib.pyplot as plt


ROOT = Path(__file__).resolve().parent
PARTITIONS = (1, 2, 4, 8, 16)
COLORS = ("#2255a4", "#078375", "#ce6126")


def measure(level: int, partitions: int) -> tuple[float, int]:
    command = [
        str(ROOT / "run.sh"),
        "--level", str(level),
        "--partitions", str(partitions),
        "--map-workers", "4",
        "--seed", "404",
    ]
    start = perf_counter()
    output = subprocess.check_output(command, text=True)
    seconds = perf_counter() - start
    match = re.search(r"shuffle=(\d+)", output)
    if match is None:
        raise ValueError(f"Missing shuffle count in harness output: {output}")
    shuffle = int(match[1])
    print(f"level={level} P={partitions} {seconds:.3f}s shuffle={shuffle}", flush=True)
    return seconds, shuffle


def plot(times: dict[tuple[int, int], list[float]], counts: dict[int, int]) -> None:
    plt.rcParams.update({"axes.spines.top": False, "axes.spines.right": False,
                         "axes.spines.left": False, "axes.axisbelow": True})
    fig, ax = plt.subplots(figsize=(7, 3.6), layout="constrained")
    for level, label, marker in [(1, "1 · По заказам", "o"), (2, "2 · С Combiner", "s")]:
        values = [mean(times[level, p]) for p in PARTITIONS]
        ax.plot(PARTITIONS, values, marker=marker, lw=2, color=COLORS[level - 1], label=label)
    ax.set_xscale("log", base=2)
    ax.set_xticks(PARTITIONS, labels=[str(p) for p in PARTITIONS])
    ax.set(xlabel="Число партиций", ylabel="Среднее время, с", ylim=(0, None))
    ax.grid(axis="y", alpha=0.25)
    ax.legend(frameon=False, loc="center left")
    fig.savefig(ROOT / "runtime.png", dpi=160)

    fig, ax = plt.subplots(figsize=(7, 3.6), layout="constrained")
    bars = ax.bar(["1 · По заказам", "2 · С Combiner", "4 · С повторами"],
                  [counts[level] for level in (1, 2, 4)], color=COLORS, width=0.55)
    ax.bar_label(bars, padding=4, weight="bold")
    ax.margins(y=0.15)
    ax.set_ylabel("Записей в shuffle")
    ax.grid(axis="y", alpha=0.25)
    fig.savefig(ROOT / "shuffle.png", dpi=160)


def main() -> None:
    times: dict[tuple[int, int], list[float]] = {
        (level, p): [] for p in PARTITIONS for level in (1, 2)
    }
    counts: dict[int, int] = {}
    with (ROOT / "measurements.csv").open("w", newline="") as file:
        writer = csv.writer(file, lineterminator="\n")
        writer.writerow(["level", "partitions", "run", "seconds", "shuffle"])
        for run in range(1, 4):
            for (level, p), samples in times.items():
                seconds, count = measure(level, p)
                samples.append(seconds)
                writer.writerow([level, p, run, round(seconds, 6), count])
                if p == 4:
                    counts[level] = count
        seconds, counts[4] = measure(4, 4)
        writer.writerow([4, 4, 1, round(seconds, 6), counts[4]])
    plot(times, counts)


if __name__ == "__main__":
    main()
