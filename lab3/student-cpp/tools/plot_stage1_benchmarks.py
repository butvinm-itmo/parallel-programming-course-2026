# /// script
# dependencies = ["matplotlib"]
# ///

"""Build the Stage 1 benchmark plots from saved measurements."""

import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
import re
from statistics import median

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt

OUTPUT = Path(__file__).resolve().parents[2] / "data" / "stage1"
COLORS = {
    "chunks": "#395877",
    "round-robin": "#168273",
    "dynamic": "#4a6bc6",
    "pending": "#a75a35",
}
MODES = tuple(COLORS)
PROFILE_COLORS = {
    "Обход маршрута": "#176881",
    "Индекс и окна": "#3e7caf",
    "Топ-10": "#519c91",
    "Выделение и копирование памяти": "#8a76b5",
    "Стек и синхронизация": "#c17940",
    "Ожидание рабочих потоков": "#aebac2",
    "Ожидание главного потока": "#dae1e5",
    "Прочее": "#82929e",
}
SAMPLE_FRAME = re.compile(r"^([\s+!|:.]*)(\d+) (.+)$")


def load_csv(path):
    with path.open(encoding="utf-8", newline="") as source:
        return list(csv.DictReader(source))


def save_plot(fig, path):
    fig.savefig(path, dpi=160, facecolor="white")
    plt.close(fig)


def setup_axes(ax):
    ax.spines[["top", "right"]].set_visible(False)
    ax.set_axisbelow(True)
    ax.grid(axis="y", color="#e1e9ed", linewidth=0.8)


def timing_medians(rows):
    groups = defaultdict(list)
    for row in rows:
        key = (row["experiment"], row["mode"], int(row["threads"]), int(row["chunk_size"]), int(row["query"]))
        groups[key].append(int(row["ms"]))
    return {key: median(samples) for key, samples in groups.items()}


def strategy_label(mode, size):
    return f"{mode}({size})" if mode == "pending" else mode


def strategy_color(mode, size):
    if mode == "pending" and size == 8:
        return "#ad4970"
    if mode == "pending" and size == 16:
        return "#693c91"
    return COLORS[mode]


def plot_speedups(output, metadata, medians):
    thread_counts = metadata["thread_counts"]
    cpus = metadata["logical_cpus"]
    modes = metadata.get("speedup_modes", [(mode, 1) for mode in MODES])
    sizes_by_mode = defaultdict(list)
    for mode, size in modes:
        sizes_by_mode[mode].append(size)
    core_samples = output / "q1-core-types.csv"
    if metadata["cpu"] == "Apple M1" and cpus == 8 and core_samples.exists():
        cpu_times = defaultdict(list)
        for row in load_csv(core_samples):
            cpu_times[row["qos"]].append(float(row["p_cpu_ms"]) + float(row["e_cpu_ms"]))
        efficiency_weight = median(cpu_times["user_initiated"]) / median(cpu_times["background"])
    else:
        efficiency_weight = None

    for query in metadata["queries"]:
        baseline = medians["speedup", "sequential", 1, 1, query]
        fig, ax = plt.subplots(figsize=(8.1, 4.6), layout="constrained")
        setup_axes(ax)
        ax.plot(thread_counts, thread_counts, "--", color="#9eabb6", linewidth=1.2, label="Идеальное ускорение")
        if efficiency_weight is not None:
            ax.plot(
                [4, 8, max(thread_counts)],
                [4, 4 + 4 * efficiency_weight, 4 + 4 * efficiency_weight],
                linestyle="-.", color="#47515b", linewidth=1.5,
                label="Идеальное ускорение с учётом типа ядер",
            )
        for mode, sizes in sizes_by_mode.items():
            size = min(sizes, key=lambda value: medians["speedup", mode, cpus, value, query])
            times = [medians["speedup", mode, threads, size, query] for threads in thread_counts]
            marker = {8: "s", 16: "D"}.get(size, "o")
            ax.plot(
                thread_counts, [baseline / elapsed for elapsed in times],
                marker=marker, label=strategy_label(mode, size), color=strategy_color(mode, size),
            )
        ax.axhline(1, linewidth=0.6, color="#9eabb6")
        ax.set(
            title=f"Q{query} · ускорение от числа потоков",
            xlabel="Потоки",
            ylabel="Ускорение, ×",
            xticks=thread_counts,
        )
        ax.legend(ncols=2, frameon=False)
        save_plot(fig, output / f"speedup-q{query}.png")


def plot_workers(output, rows):
    samples_by_mode = defaultdict(lambda: defaultdict(list))
    for row in rows:
        key = (row["mode"], int(row.get("chunk_size", 1)))
        samples_by_mode[key][int(row["run"])].append(row)
    cols = min(3, len(samples_by_mode))
    rows_count = (len(samples_by_mode) + cols - 1) // cols
    fig, axes = plt.subplots(
        rows_count, cols, figsize=(4 * cols, 2.9 * rows_count),
        sharey=True, squeeze=False, layout="constrained",
    )
    fig.suptitle(f'Q1 · работа потоков · {rows[0]["threads"]} потоков')
    for ax, ((mode, size), samples_by_run) in zip(axes.flat, samples_by_mode.items()):
        runs = list(samples_by_run.values())
        middle = median(int(rows[0]["wall_ms"]) for rows in runs)
        chosen = min(runs, key=lambda rows: abs(int(rows[0]["wall_ms"]) - middle))
        workers = [int(row["worker"]) for row in chosen]
        cpu_ms = [float(row["cpu_ms"]) for row in chosen]
        setup_axes(ax)
        bars = ax.bar(workers, cpu_ms, color=strategy_color(mode, size), width=0.75)
        ax.bar_label(bars, fmt="%.0f", padding=2, fontsize=8)
        ax.set(title=strategy_label(mode, size), xticks=workers)
        ax.margins(y=0.15)
    for ax in list(axes.flat)[len(samples_by_mode):]:
        ax.set_visible(False)
    fig.supxlabel("Номер потока")
    fig.supylabel("CPU-время, мс")
    save_plot(fig, output / "workers-q1.png")


def plot_chunk_sizes(output, cpus, medians, rows):
    samples = defaultdict(list)
    for row in rows:
        key = (int(row["query"]), row["mode"], int(row["chunk_size"]))
        samples[key].append(int(row["ms"]))
    if rows:
        cpus = int(rows[0]["threads"])
    dynamic_q1 = {
        size: elapsed
        for (_, mode, threads, size, query), elapsed in medians.items()
        if mode == "dynamic" and threads == cpus and query == 1
    }
    queries = sorted({query for query, _, _ in samples}) if rows else [1]
    pending_sizes = sorted({size for _, mode, size in samples if mode == "pending"})
    sizes = sorted(set(pending_sizes) | dynamic_q1.keys())
    shape = (2, 2) if rows else (1, 1)
    figsize = (9.3, 6.5) if rows else (7.6, 4.1)
    fig, axes = plt.subplots(*shape, figsize=figsize, sharex=True, squeeze=False, layout="constrained")
    fig.suptitle(f"Размер порции · {cpus} потоков")
    for ax, query in zip(axes.flat, queries, strict=True):
        setup_axes(ax)
        if rows:
            times = [median(samples[query, "pending", size]) for size in pending_sizes]
            ax.plot(pending_sizes, times, marker="o", color=COLORS["pending"], label="pending · частичные маршруты")
        if query == 1 and dynamic_q1:
            dynamic_sizes = sorted(dynamic_q1)
            ax.plot(dynamic_sizes, [dynamic_q1[size] for size in dynamic_sizes],
                    marker="o", color=COLORS["dynamic"], label="dynamic · первые рейсы")
        elif rows:
            reference = median(samples[query, "dynamic", 1])
            line = ax.axhline(reference, linestyle="--", color=COLORS["dynamic"], label="dynamic(1)")
            if query == 2:
                ax.legend(handles=[line], frameon=False)
        ax.set_xscale("log", base=2)
        ax.set_xticks(sizes, [str(size) for size in sizes])
        ax.set_title(f"Q{query}")
    axes[0, 0].legend(frameon=False)
    fig.supxlabel("Размер порции")
    fig.supylabel("Медиана, мс")
    save_plot(fig, output / "chunk-sizes.png")


def exclusive_stacks(path):
    content = path.read_text(encoding="utf-8")
    tree = content.split("Call graph:\n", 1)[1].split("\nTotal number in stack", 1)[0]
    frames = []
    stack = []
    for line in tree.splitlines():
        match = SAMPLE_FRAME.fullmatch(line)
        if not match:
            if line.strip():
                raise ValueError(f"{path.name}: unrecognized sample line: {line!r}")
            continue
        prefix, count, description = match.groups()
        depth = len(prefix)
        while stack and stack[-1]["depth"] >= depth:
            stack.pop()
        name = description.split("  (in ", 1)[0]
        count = int(count)
        frame = {"depth": depth, "name": name, "samples": count, "parents": tuple(item["name"] for item in stack)}
        if stack:
            stack[-1]["samples"] -= count
        stack.append(frame)
        frames.append(frame)

    if not frames or any(frame["samples"] < 0 for frame in frames):
        raise ValueError(f"{path.name}: inconsistent sample call tree")
    return aggregate_stacks(frames)


def aggregate_stacks(frames):
    stacks = Counter()
    for frame in frames:
        if frame["samples"]:
            stacks[(*frame["parents"], frame["name"])] += frame["samples"]
    return stacks


def profile_category(stack):
    leaf = stack[-1]
    if any(token in leaf for token in ("cvwait", "mutexwait", "ulock_wait", "semwait", "semaphore_wait", "mach_msg", "kevent")):
        if "com.apple.main-thread" in stack[0]:
            return "Ожидание главного потока"
        return "Ожидание рабочих потоков"
    if any(fragment in name for name in stack for fragment in ("pending_stack::", "pthread_mutex", "std::__1::mutex")):
        return "Стек и синхронизация"
    if any(fragment in name for name in stack for fragment in ("add_hit_and_update_top", "compare_routes")):
        return "Топ-10"
    if any(fragment in name for name in stack for fragment in (
        "find_flights_from_in_window", "departures_between", "lower_bound", "upper_bound", "__hash_table",
    )):
        return "Индекс и окна"
    if any(token in leaf for token in ("malloc", "memmove", "memcpy", "operator new", "operator delete", "free")):
        return "Выделение и копирование памяти"
    if any("search_route(" in name for name in stack):
        return "Обход маршрута"
    return "Прочее"


def plot_profiles(output):
    modes = ("sequential", *MODES)
    samples = {}
    for mode in modes:
        stacks = exclusive_stacks(output / "profiles" / f"{mode}.txt")
        samples[mode] = Counter()
        for stack, count in stacks.items():
            samples[mode][profile_category(stack)] += count

    fig, ax = plt.subplots(figsize=(9.7, 4.3), layout="constrained")
    setup_axes(ax)
    ax.grid(axis="y", visible=False)
    left = [0.0] * len(modes)
    for category, color in PROFILE_COLORS.items():
        width = [100 * samples[mode][category] / sum(samples[mode].values()) for mode in modes]
        if any(width):
            ax.barh(modes, width, left=left, color=color, label=category)
            left = [start + size for start, size in zip(left, width)]
    ax.invert_yaxis()
    ax.set(xlim=(0, 100), title="Q1 · где находились потоки во время поиска", xlabel="Доля сэмплов стеков, %")
    ax.legend(loc="upper center", bbox_to_anchor=(0.5, -0.18), ncols=3, frameon=False, fontsize=9)
    save_plot(fig, output / "profile-q1.png")

    with (output / "profile-samples.csv").open("w", encoding="utf-8", newline="") as file:
        writer = csv.writer(file)
        writer.writerow(("mode", "category", "samples"))
        for mode, counts in samples.items():
            for category in PROFILE_COLORS:
                writer.writerow((mode, category, counts[category]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=OUTPUT)
    args = parser.parse_args()
    output = args.input
    metadata = json.loads((output / "metadata.json").read_text(encoding="utf-8"))
    medians = timing_medians(load_csv(output / "timings.csv"))
    plt.rcParams["font.family"] = "DejaVu Sans"
    plot_speedups(output, metadata, medians)
    pending_samples = output / "pending-chunks.csv"
    plot_chunk_sizes(output, metadata["logical_cpus"], medians, load_csv(pending_samples) if pending_samples.exists() else [])
    plot_workers(output, load_csv(output / "workers.csv"))
    if (output / "profiles").is_dir():
        plot_profiles(output)


if __name__ == "__main__":
    main()
