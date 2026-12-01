// Standalone macOS benchmark. Reuse the Stage 1 solver without changing its CLI.
#define main stage1_cli_main
#include "../src/stage1.cpp"
#undef main

#include <mach/mach_time.h>
#include <pthread.h>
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

std::string sysctl_name(const char* key) {
    std::array<char, 32> value{};
    std::size_t size = value.size();
    if (sysctlbyname(key, value.data(), &size, nullptr, 0) != 0) {
        throw std::system_error(errno, std::generic_category(), key);
    }
    return value.data();
}

int main(int argc, char* argv[]) {
    if (argc != 3) {
        std::cerr << "usage: " << argv[0] << " <schedule.bin> <queries.txt>\n";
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
        const auto& q1 = queries.at(0);
        const auto expected = search_sequential(index, q1);

        const auto same_route = [](const route& a, const route& b) {
            return a.price == b.price && a.count == b.count && a.flights == b.flights;
        };
        constexpr int warmups = 2;
        constexpr int runs = 10;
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
                if (result.count != expected.count || !std::ranges::equal(result.hits, expected.hits, same_route)) {
                    throw std::runtime_error("Q1 search result changed");
                }
                if (repeat >= warmups) {
                    const auto cpu_ms = [&](std::size_t level) {
                        return (after[level].user_ticks - before[level].user_ticks +
                                after[level].system_ticks - before[level].system_ticks) *
                               milliseconds_per_tick;
                    };
                    const double wall_ms = std::chrono::duration<double, std::milli>(elapsed).count();
                    std::cout << labels[mode] << ',' << repeat - warmups + 1 << ',' << wall_ms << ',' << cpu_ms(0) << ','
                              << cpu_ms(1) << '\n';
                }
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
