# /// script
# dependencies = ["matplotlib"]
# ///

"""Plot Q1 branch costs and the measured dynamic schedule."""

import csv
from collections import defaultdict
from pathlib import Path
from statistics import median

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt


OUTPUT = Path(__file__).resolve().parents[2] / "data" / "stage1"


def solo_tail(run):
    finishes = {}
    for row in run:
        worker = int(row["worker"])
        finishes[worker] = max(finishes.get(worker, 0.0), float(row["end_ms"]))
    return sorted(finishes.values())[-2:]


def plot(costs, run, number, threads):
    fig, (cost_ax, time_ax) = plt.subplots(2, 1, figsize=(10, 6), layout="constrained")
    longest = costs[0][0]
    normal, highlight = "#395877", "#bd5a34"
    cost_ax.bar(range(len(costs)), [weight for _, weight in costs], color=[highlight] + [normal] * (len(costs) - 1))
    cost_ax.set(title="Q1 · стоимость веток на одном потоке", ylabel="CPU, мс", xticks=[])
    cost_ax.set_xlabel(f"{len(costs)} первых рейсов, по убыванию CPU-времени")

    tail_start, finish = solo_tail(run)
    time_ax.axvspan(tail_start, finish, color="#f5e1d5")
    for row in run:
        worker = int(row["worker"])
        begin = float(row["begin_ms"])
        end = float(row["end_ms"])
        color = highlight if row["flight_id"] == longest else normal
        time_ax.barh(worker, end - begin, left=begin, height=0.65, color=color, edgecolor="white", linewidth=0.35)
    time_ax.set(
        title=f"Q1 · {threads} потоков, прогон №{number}",
        xlabel="Время с начала запроса, мс",
        ylabel="Поток",
        xlim=(0, finish * 1.04),
        yticks=range(1, threads + 1),
    )
    time_ax.invert_yaxis()
    for ax in (cost_ax, time_ax):
        ax.spines[["top", "right"]].set_visible(False)
    fig.savefig(OUTPUT / "branches-q1.png", dpi=160, facecolor="white")
    plt.close(fig)


def main():
    cpu_by_flight = defaultdict(list)
    runs = defaultdict(list)
    with (OUTPUT / "branches-q1.csv").open(newline="", encoding="utf-8") as source:
        rows = list(csv.DictReader(source))
    threads = max(int(row["threads"]) for row in rows)
    for row in rows:
        if int(row["threads"]) == 1:
            cpu_by_flight[row["flight_id"]].append(float(row["cpu_ms"]))
        else:
            runs[int(row["run"])].append(row)
    costs = sorted(((flight, median(xs)) for flight, xs in cpu_by_flight.items()), key=lambda item: -item[1])
    total = sum(weight for _, weight in costs)
    longest, longest_cost = costs[0]
    lower = max(total / threads, longest_cost)
    loads = [0.0] * threads
    for _, weight in costs:
        worker = min(range(threads), key=loads.__getitem__)
        loads[worker] += weight

    wall = median(float(run[0]["query_ms"]) for run in runs.values())
    number, run = min(runs.items(), key=lambda pair: abs(float(pair[1][0]["query_ms"]) - wall))
    tails = [end - start for start, end in map(solo_tail, runs.values())]
    tail_start, finish = solo_tail(run)
    last = max(run, key=lambda row: float(row["end_ms"]))
    last_ids = sorted({max(r, key=lambda row: float(row["end_ms"]))["flight_id"] for r in runs.values()})

    print(f"{len(costs)} branches: total {total:.2f} ms, longest {longest} {longest_cost:.2f} ms")
    print(f"Equal-core model at {threads}: lower bound {lower:.2f} ms, feasible schedule {max(loads):.2f} ms")
    print(f"Single-worker tail: median {median(tails):.2f} ms, range {min(tails):.2f}–{max(tails):.2f} ms")
    print(f"Flights that finished last across runs: {', '.join(last_ids)}")
    print(f"Run {number}: wall {run[0]['query_ms']} ms, tail {tail_start:.2f}–{finish:.2f} ms, last {last['flight_id']}")
    plot(costs, run, number, threads)


if __name__ == "__main__":
    main()
