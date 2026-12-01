// Standalone macOS benchmark. Reuse the Stage 1 solver without changing its CLI.
#define main stage1_cli_main
#include "../src/stage1.cpp"
#undef main

#include <mach/mach_time.h>
#include <pthread.h>
#include <random>
#include <sys/sysctl.h>

// Private macOS interface documented in XNU's bsd/sys/resource_private.h.
extern "C" int thread_selfcounts(uint32_t kind, void* destination, std::size_t size);

struct core_count {
    uint64_t instructions;
    uint64_t cycles;
    uint64_t user_ticks;
    uint64_t system_ticks;
};

std::array<core_count, 2> read_core_counts() {
    constexpr uint32_t time_cpi_per_perf_level = 4;
    std::array<core_count, 2> counts{};
    if (thread_selfcounts(time_cpi_per_perf_level, counts.data(), sizeof(counts)) != 0) {
        throw std::system_error(errno, std::generic_category(), "thread_selfcounts");
    }
    return counts;
}

double cpu_ms(const core_count& before, const core_count& after, double milliseconds_per_tick) {
    return (after.user_ticks - before.user_ticks + after.system_ticks - before.system_ticks) * milliseconds_per_tick;
}

void check_result(const search_result& result, const search_result& expected) {
    const auto same_route = [](const route& a, const route& b) {
        return a.price == b.price && a.count == b.count && a.flights == b.flights;
    };
    if (result.count != expected.count || !std::ranges::equal(result.hits, expected.hits, same_route)) {
        throw std::runtime_error("search result differs from sequential");
    }
}

constexpr int warmups = 2;
constexpr int runs = 10;

struct worker_counts {
    std::array<core_count, 2> before;
    std::array<core_count, 2> after;
};

search_result measure_workers(
    const flight_index& index,
    const query& q,
    std::size_t threads,
    parallel_strategy mode,
    std::vector<worker_counts>& counts
) {
    const auto* flights_to = index.find_flights_to(q.to);
    const int32_t day_start = q.day * 1440;
    const auto first_flights = find_flights_from_in_window(index.flights_by_from, q.from, day_start, day_start + 1439);
    if (!flights_to || first_flights.size() < threads) {
        throw std::runtime_error("query cannot use the requested number of first-flight workers");
    }
    counts.resize(threads);
    const auto strategy = make_strategy(mode, first_flights, threads, 1);
    const auto search = [&](std::size_t worker) {
        counts[worker].before = read_core_counts();
        auto result = search_worker(index, *flights_to, q, *strategy, worker, nullptr);
        counts[worker].after = read_core_counts();
        return result;
    };
    return run_search_threads(threads, search, nullptr);
}

void bench_parallel(const flight_index& index, const std::vector<query>& queries, double milliseconds_per_tick) {
    constexpr std::array<std::size_t, 4> query_ids{1, 2, 6, 11};
    std::array<search_result, query_ids.size()> expected;
    for (std::size_t i = 0; i < query_ids.size(); ++i) {
        expected[i] = search_sequential(index, queries.at(query_ids[i] - 1));
    }

    struct config {
        parallel_strategy mode;
        std::size_t threads;
    };

    std::vector<config> configs;
    for (const auto threads : {2, 4, 8}) {
        configs.push_back({parallel_strategy::round_robin, static_cast<std::size_t>(threads)});
        configs.push_back({parallel_strategy::dynamic, static_cast<std::size_t>(threads)});
    }
    std::mt19937 random(42);
    std::cout << "query,mode,threads,run,order,worker,wall_ms,p_cpu_ms,e_cpu_ms,p_instructions,e_instructions\n";
    for (int repeat = 0; repeat < warmups + runs; ++repeat) {
        for (std::size_t i = 0; i < query_ids.size(); ++i) {
            std::ranges::shuffle(configs, random);
            for (std::size_t order = 0; order < configs.size(); ++order) {
                const auto [mode, threads] = configs[order];
                std::vector<worker_counts> counts;
                const auto start = std::chrono::steady_clock::now();
                const auto result = measure_workers(index, queries.at(query_ids[i] - 1), threads, mode, counts);
                const auto elapsed = std::chrono::steady_clock::now() - start;
                check_result(result, expected[i]);
                if (repeat < warmups) {
                    continue;
                }
                const auto label = mode == parallel_strategy::dynamic ? "dynamic" : "round-robin";
                const double wall_ms = std::chrono::duration<double, std::milli>(elapsed).count();
                for (std::size_t worker = 0; worker < counts.size(); ++worker) {
                    const auto& [before, after] = counts[worker];
                    std::cout << query_ids[i] << ',' << label << ',' << threads << ',' << repeat - warmups + 1 << ','
                              << order + 1 << ',' << worker + 1 << ',' << wall_ms << ','
                              << cpu_ms(before[0], after[0], milliseconds_per_tick) << ','
                              << cpu_ms(before[1], after[1], milliseconds_per_tick) << ','
                              << after[0].instructions - before[0].instructions << ','
                              << after[1].instructions - before[1].instructions << '\n';
                }
            }
        }
    }
}

std::string sysctl_name(const char* key) {
    std::array<char, 32> value{};
    std::size_t size = value.size();
    if (sysctlbyname(key, value.data(), &size, nullptr, 0) != 0) {
        throw std::system_error(errno, std::generic_category(), key);
    }
    return value.data();
}

int main(int argc, char* argv[]) {
    const bool parallel = argc == 4 && std::string_view(argv[3]) == "parallel";
    if (argc != 3 && !parallel) {
        std::cerr << "usage: " << argv[0] << " <schedule.bin> <queries.txt> [parallel]\n";
        return 2;
    }

    try {
        if (sysctl_name("hw.perflevel0.name") != "Performance" || sysctl_name("hw.perflevel1.name") != "Efficiency") {
            throw std::runtime_error("expected Performance and Efficiency core types");
        }

        mach_timebase_info_data_t timebase{};
        if (mach_timebase_info(&timebase) != KERN_SUCCESS || timebase.denom == 0) {
            throw std::runtime_error("cannot read Mach timebase");
        }
        const double milliseconds_per_tick = 1e-6 * timebase.numer / timebase.denom;
        const auto schedule = lab3::schedule::open(argv[1]);
        const auto queries = read_queries(schedule, argv[2]);
        const flight_index index(schedule);
        if (parallel) {
            bench_parallel(index, queries, milliseconds_per_tick);
            return 0;
        }
        const auto& q1 = queries.at(0);
        const auto expected = search_sequential(index, q1);

        constexpr std::array classes{QOS_CLASS_USER_INITIATED, QOS_CLASS_BACKGROUND};
        constexpr std::array labels{"user_initiated", "background"};

        std::cout << "qos,run,wall_ms,p_cpu_ms,e_cpu_ms\n";
        for (int repeat = 0; repeat < warmups + runs; ++repeat) {
            for (std::size_t offset = 0; offset < classes.size(); ++offset) {
                const auto mode = (repeat + offset) % classes.size();
                const int error = pthread_set_qos_class_self_np(classes[mode], 0);
                if (error != 0) {
                    throw std::system_error(error, std::generic_category(), "pthread_set_qos_class_self_np");
                }

                const auto before = read_core_counts();
                const auto start = std::chrono::steady_clock::now();
                const auto result = search_sequential(index, q1);
                const auto elapsed = std::chrono::steady_clock::now() - start;
                const auto after = read_core_counts();
                check_result(result, expected);
                if (repeat >= warmups) {
                    const double wall_ms = std::chrono::duration<double, std::milli>(elapsed).count();
                    std::cout << labels[mode] << ',' << repeat - warmups + 1 << ',' << wall_ms << ','
                              << cpu_ms(before[0], after[0], milliseconds_per_tick) << ','
                              << cpu_ms(before[1], after[1], milliseconds_per_tick) << '\n';
                }
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
