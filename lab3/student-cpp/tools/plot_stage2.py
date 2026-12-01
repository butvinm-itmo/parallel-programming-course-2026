# /// script
# dependencies = ["matplotlib"]
# ///

"""Plot the Stage 2 rate sweeps and the Little's-law estimate."""

import argparse
from collections import defaultdict
import csv
from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt


def plot_metrics(series, output, compare_async):
    fig, axes = plt.subplots(1, 2, figsize=(9.4, 4), sharex=True, layout="constrained")
    fig.suptitle("Stage 2 · blocking и async" if compare_async else "Stage 2 · блокирующая версия")
    rates = sorted({float(row["search_rate"]) for rows in series.values() for row in rows})
    for ax, metric, ylabel, limit in zip(
        axes, ("p99_ms", "answered_pct"), ("p99, мс", "Answered, %"), (300, 98)
    ):
        ax.axhline(limit, color="#6e757c", linestyle="--", label="Порог стенда")
        for label, rows in series.items():
            line, = ax.plot(
                [float(row["search_rate"]) for row in rows],
                [float(row[metric]) for row in rows],
                marker="o", label=label,
            )
            for row in rows:
                if row["result"] == "fails":
                    ax.scatter(float(row["search_rate"]), float(row[metric]), marker="x",
                               color=line.get_color(), s=95, zorder=4)
        ax.set(xlabel="Поисков/с", ylabel=ylabel)
        if compare_async:
            ax.set_xscale("log")
            ax.minorticks_off()
        ax.set_xticks(rates, labels=[f"{rate:g}" for rate in rates])
        ax.grid(axis="y", alpha=0.25)
    if compare_async:
        handles, labels = axes[0].get_legend_handles_labels()
        fig.legend(handles, labels, loc="outside lower center", ncols=len(labels), frameon=False)
    else:
        axes[0].legend(frameon=False)
    filename = "metrics.png" if compare_async else "blocking-metrics.png"
    fig.savefig(output / filename, dpi=160, facecolor="white")
    plt.close(fig)


def plot_capacity(rows_by_pool, output):
    fig, ax = plt.subplots(figsize=(8.4, 3.4), layout="constrained")
    measured_rates = set()
    for pool, rows in rows_by_pool.items():
        for result, color, marker in (("HOLDS", "#216e5b", "o"), ("fails", "#a54424", "x")):
            rates = [
                float(row["search_rate"])
                for row in rows
                if row["result"] == result and float(row["search_rate"]) >= 25
            ]
            if rates:
                ax.scatter(rates, [pool] * len(rates), color=color, marker=marker, s=60, label=result)
                measured_rates.update(rates)
        ax.scatter(float(rows[0]["estimated_searches_per_second"]), pool,
                   facecolors="none", edgecolors="#38567a", marker="D", s=55, label="Оценка по Литтлу")
    handles, labels = ax.get_legend_handles_labels()
    legend = dict(zip(labels, handles))
    ax.legend(legend.values(), legend.keys(), loc="upper center", bbox_to_anchor=(0.5, -0.22),
              ncols=len(legend), frameon=False)
    ax.set(title="Пропускная способность блокирующего пула", xlabel="Поисков/с",
           ylabel="Воркеров get()", yticks=list(rows_by_pool))
    ax.set_xticks(sorted(measured_rates))
    ax.margins(y=0.4)
    ax.grid(axis="x", alpha=0.25)
    fig.savefig(output / "blocking-pool-capacity.png", dpi=160, facecolor="white")
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default = Path(__file__).resolve().parents[2] / "data" / "stage2" / "little-law.csv"
    parser.add_argument("--input", type=Path, default=default)
    parser.add_argument("--async-input", type=Path)
    args = parser.parse_args()
    rows_by_pool = defaultdict(list)
    with args.input.open(newline="", encoding="utf-8") as source:
        for row in csv.DictReader(source):
            rows_by_pool[int(row["pool"])].append(row)
    for rows in rows_by_pool.values():
        rows.sort(key=lambda row: float(row["search_rate"]))
    series = {f"blocking · {pool}": rows for pool, rows in rows_by_pool.items()}
    plot_metrics(series, args.input.parent, compare_async=False)
    async_input = args.async_input or args.input.with_name("async.csv")
    if args.async_input is not None or async_input.is_file():
        with async_input.open(newline="", encoding="utf-8") as source:
            series["async"] = sorted(csv.DictReader(source), key=lambda row: float(row["search_rate"]))
        plot_metrics(series, args.input.parent, compare_async=True)
    plot_capacity(rows_by_pool, args.input.parent)


if __name__ == "__main__":
    main()
