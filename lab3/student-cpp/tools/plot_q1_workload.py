# /// script
# dependencies = ["matplotlib"]
# ///

"""Draw the Q1 search tree."""

import csv
from collections import defaultdict
from math import log1p
from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt
from matplotlib.lines import Line2D


def iterations_by_first_airport(first_flights):
    counts = defaultdict(int)
    for flight in first_flights.values():
        counts[flight["airport"]] += int(flight["candidates"])

    airports = sorted(counts, key=lambda airport: (-counts[airport], airport))
    return airports, [counts[airport] for airport in airports]


def number(value):
    return f"{value:,}".replace(",", " ")


def draw_compact_bars(ax, counts, colors, max_count, log_scale=False):
    heights = [log1p(count) for count in counts] if log_scale else counts
    max_height = log1p(max_count) if log_scale else max_count
    ax.bar(range(len(counts)), heights, width=0.92, linewidth=0, color=colors)
    ax.axhline(0, color="#b8c7ce", linewidth=0.6, clip_on=False)
    ax.set(xlim=(-0.65, len(counts) - 0.35), ylim=(0, max_height * 1.24))
    ax.axis("off")
    for i, align in ((0, "left"), (len(counts) - 1, "right")):
        ax.annotate(number(counts[i]), (i, heights[i]), xytext=(0, 4),
                    textcoords="offset points", ha=align, fontsize=9, color="#172937")


def plot_search_tree(first_flights, branches_by_flight, output):
    light_id = next(flight_id for flight_id, flight in first_flights.items() if flight["airport"] == "KWI")
    heavy_id = max(first_flights, key=lambda flight_id: int(first_flights[flight_id]["candidates"]))
    selections = [(heavy_id, "#176881"), (light_id, "#87614c")]
    colors = {first_flights[flight_id]["airport"]: color for flight_id, color in selections}

    plt.rcParams["font.family"] = "DejaVu Sans"
    fig = plt.figure(figsize=(10.6, 4.8), dpi=160)
    fig.text(0.06, 0.91, "Q1 · DYX → CDG", fontsize=17, weight="bold", color="#172937")
    fig.text(0.06, 0.84, "Итерации for после первого рейса", fontsize=10, color="#496372")

    airports, counts = iterations_by_first_airport(first_flights)
    root = fig.add_axes([0.06, 0.59, 0.88, 0.24])
    draw_compact_bars(root, counts, [colors.get(airport, "#cdd8dd") for airport in airports], max(counts))

    branch_scale = max(
        int(branch["final_candidates"])
        for flight_id, _ in selections
        for branch in branches_by_flight[flight_id]
    )
    for left, (flight_id, color) in zip((0.06, 0.53), selections):
        child = fig.add_axes([left, 0.13, 0.41, 0.27])
        flight = first_flights[flight_id]
        minute = int(flight["departure_minute"])
        child.set_title(f"{flight['airport']} · {minute // 60:02d}:{minute % 60:02d}",
                        fontsize=12, weight="bold", color=color, pad=8)
        counts = sorted((int(branch["final_candidates"]) for branch in branches_by_flight[flight_id]), reverse=True)
        draw_compact_bars(child, counts, color, branch_scale, log_scale=True)

        root_x, _ = fig.transFigure.inverted().transform(root.transData.transform((airports.index(flight["airport"]), 0)))
        child_x = left + 0.41 / 2
        fig.add_artist(Line2D(
            [root_x, root_x, child_x, child_x], [0.581, 0.528, 0.528, 0.463],
            transform=fig.transFigure, color=color, alpha=0.65, linewidth=1.1,
        ))

    fig.text(0.06, 0.055, "Итерации for по рейсам в CDG · логарифмическая шкала", fontsize=10, color="#496372")

    fig.savefig(output, facecolor="white")
    plt.close(fig)


def main():
    data_dir = Path(__file__).resolve().parents[2] / "data" / "stage1"
    with (data_dir / "q1-workload.csv").open(encoding="utf-8", newline="") as source:
        first_flights = {row["id"]: row for row in csv.DictReader(source)}

    branches_by_flight = defaultdict(list)
    with (data_dir / "q1-branches.csv").open(encoding="utf-8", newline="") as source:
        for row in csv.DictReader(source):
            branches_by_flight[row["first_flight_id"]].append(row)

    plot_search_tree(first_flights, branches_by_flight, data_dir / "q1-search-tree.png")


if __name__ == "__main__":
    main()
