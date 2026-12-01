#include "schedule.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct query {
    std::string from;
    std::string to;
    int day = 0;
};

constexpr std::size_t max_flights_per_route = 3;

struct route {
    std::array<const lab3::flight*, max_flights_per_route> flights{};
    std::size_t count = 0;
    int32_t price = 0;

    int32_t duration() const {
        return flights[count - 1]->arr - flights.front()->dep;
    }

    bool visits(std::string_view airport) const {
        for (std::size_t i = 0; i < count; ++i) {
            if (flights[i]->to == airport) {
                return true;
            }
        }
        return false;
    }

    route extended_by(const lab3::flight& flight) const {
        auto new_route = *this;
        new_route.flights[new_route.count] = &flight;
        ++new_route.count;
        new_route.price += flight.base_price;
        return new_route;
    }
};

bool compare_routes(const route& lhs, const route& rhs) {
    if (lhs.price != rhs.price) {
        return lhs.price < rhs.price;
    }
    const auto lhs_duration = lhs.duration();
    const auto rhs_duration = rhs.duration();
    if (lhs_duration != rhs_duration) {
        return lhs_duration < rhs_duration;
    }
    const auto common_size = std::min(lhs.count, rhs.count);
    for (std::size_t i = 0; i < common_size; ++i) {
        if (lhs.flights[i]->id != rhs.flights[i]->id) {
            return lhs.flights[i]->id < rhs.flights[i]->id;
        }
    }
    return lhs.count < rhs.count;
}

constexpr std::size_t top_size = 10;

struct search_result {
    uint64_t count = 0;
    std::vector<route> hits;
};

struct flight_index {
  private:
    std::unordered_map<std::string, std::vector<lab3::flight>> flights_;

  public:
    using flights_by_airport = std::unordered_map<std::string_view, std::vector<const lab3::flight*>>;

    flights_by_airport flights_by_from;
    std::unordered_map<std::string_view, flights_by_airport> flights_by_to;

    explicit flight_index(const lab3::schedule& schedule) {
        for (int32_t flight_id = 0; flight_id < schedule.n_flights; ++flight_id) {
            const auto flight = schedule.get(flight_id);
            flights_[flight.from].push_back(flight);
        }
        for (auto& [from, flights] : flights_) {
            std::ranges::sort(flights, {}, &lab3::flight::dep);
            auto& departures = flights_by_from[from];
            departures.reserve(flights.size());
            for (const auto& flight : flights) {
                departures.push_back(&flight);
                flights_by_to[flight.to][from].push_back(&flight);
            }
        }
    }

    const flights_by_airport* find_flights_to(std::string_view to) const {
        const auto flights = flights_by_to.find(to);
        if (flights == flights_by_to.end()) {
            return nullptr;
        }
        return &flights->second;
    }
};

auto departures_between(const auto& flights, int32_t begin, int32_t end) {
    const auto first = std::ranges::lower_bound(flights, begin, {}, &lab3::flight::dep);
    const auto last = std::ranges::upper_bound(first, flights.end(), end, {}, &lab3::flight::dep);
    return std::ranges::subrange(first, last);
}

std::span<const lab3::flight* const> find_flights_from_in_window(
    const flight_index::flights_by_airport& flights_by_from,
    std::string_view from,
    int32_t departure_begin,
    int32_t departure_end
) {
    const auto flights_from_here = flights_by_from.find(from);
    if (flights_from_here == flights_by_from.end()) {
        return {};
    }
    return departures_between(flights_from_here->second, departure_begin, departure_end);
}

void add_hit_and_update_top(search_result& result, const route& hit) {
    if (result.hits.size() == top_size && !compare_routes(hit, result.hits.back())) {
        return;
    }
    const auto position = std::ranges::lower_bound(result.hits, hit, compare_routes);
    result.hits.insert(position, hit);
    if (result.hits.size() > top_size) {
        result.hits.pop_back();
    }
}

void search_route(
    const flight_index& index,
    const flight_index::flights_by_airport& flights_to,
    const query& query,
    const route& current,
    std::vector<route>& continuations,
    search_result& result
) {
    const int32_t day_start = query.day * 1440;
    const auto* last = current.count == 0 ? nullptr : current.flights[current.count - 1];
    const auto& from = last ? last->to : query.from;
    const int32_t departure_begin = last ? last->arr + 60 : day_start;
    const int32_t departure_end = last ? last->arr + 360 : day_start + 1439;

    if (last && current.count + 1 == max_flights_per_route) {
        const auto flights_to_query_to = find_flights_from_in_window(flights_to, from, departure_begin, departure_end);

        result.count += flights_to_query_to.size();

        const int32_t price_limit = result.hits.size() == top_size
                                        ? result.hits.back().price - current.price
                                        : std::numeric_limits<int32_t>::max();

        for (const auto* flight : flights_to_query_to) {
            if (flight->base_price <= price_limit) {
                add_hit_and_update_top(result, current.extended_by(*flight));
            }
        }
    } else {
        const auto flights_in_window = find_flights_from_in_window(index.flights_by_from, from, departure_begin, departure_end);
        for (const auto* flight : flights_in_window) {
            if (flight->to == query.to) {
                ++result.count;
                add_hit_and_update_top(result, current.extended_by(*flight));
            } else if (current.count + 1 < max_flights_per_route && flight->to != query.from && !current.visits(flight->to)) {
                continuations.push_back(current.extended_by(*flight));
            }
        }
    }
}

void search_pending(
    const flight_index& index,
    const flight_index::flights_by_airport& flights_to,
    const query& query,
    std::vector<route>& pending,
    search_result& result
) {
    while (!pending.empty()) {
        const auto route = pending.back();
        pending.pop_back();
        search_route(index, flights_to, query, route, pending, result);
    }
}

search_result search_sequential(const flight_index& index, const query& query) {
    search_result result;
    const auto* flights_to = index.find_flights_to(query.to);
    if (query.from == query.to || !flights_to) {
        return result;
    }

    result.hits.reserve(top_size + 1);
    std::vector<route> pending(1);
    search_pending(index, *flights_to, query, pending, result);
    return result;
}

enum class parallel_strategy {
    chunks,
    round_robin,
    dynamic,
};

struct Strategy {
    using flight_batch = std::span<const lab3::flight* const>;

    virtual ~Strategy() = default;
    virtual std::optional<flight_batch> next(std::size_t worker) = 0;
};

class Chunks : public Strategy {
    std::vector<flight_batch> assigned_;

  public:
    Chunks(flight_batch first_flights, std::size_t thread_count)
        : assigned_(thread_count) {
        const auto chunk_size = first_flights.size() / thread_count;
        const auto remainder = first_flights.size() % thread_count;
        for (std::size_t worker = 0; worker < thread_count; ++worker) {
            const auto begin = worker * chunk_size + std::min(worker, remainder);
            const auto size = chunk_size + (worker < remainder);
            assigned_[worker] = first_flights.subspan(begin, size);
        }
    }

    std::optional<flight_batch> next(std::size_t worker) override {
        const auto flights = std::exchange(assigned_[worker], {});
        if (flights.empty()) {
            return std::nullopt;
        }
        return flights;
    }
};

class RoundRobin : public Strategy {
    struct assignment {
        std::vector<const lab3::flight*> flights;
        bool issued = false;
    };

    std::vector<assignment> assigned_;

  public:
    RoundRobin(flight_batch first_flights, std::size_t thread_count)
        : assigned_(thread_count) {
        for (std::size_t i = 0; i < first_flights.size(); ++i) {
            assigned_[i % thread_count].flights.push_back(first_flights[i]);
        }
    }

    std::optional<flight_batch> next(std::size_t worker) override {
        auto& work = assigned_[worker];
        if (work.issued) {
            return std::nullopt;
        }
        work.issued = true;
        return flight_batch(work.flights);
    }
};

class Dynamic : public Strategy {
    flight_batch first_flights_;
    std::size_t chunk_size_;
    std::atomic<std::size_t> next_flight_{0};

  public:
    Dynamic(flight_batch first_flights, std::size_t chunk_size)
        : first_flights_(first_flights),
          chunk_size_(std::min(chunk_size, first_flights.size())) {
    }

    std::optional<flight_batch> next(std::size_t) override {
        const auto i = next_flight_.fetch_add(chunk_size_, std::memory_order_relaxed);
        if (i >= first_flights_.size()) {
            return std::nullopt;
        }
        return first_flights_.subspan(i, std::min(chunk_size_, first_flights_.size() - i));
    }
};

std::unique_ptr<Strategy> make_strategy(
    parallel_strategy mode,
    Strategy::flight_batch first_flights,
    std::size_t thread_count,
    std::size_t chunk_size
) {
    switch (mode) {
    case parallel_strategy::chunks:
        return std::make_unique<Chunks>(first_flights, thread_count);
    case parallel_strategy::round_robin:
        return std::make_unique<RoundRobin>(first_flights, thread_count);
    case parallel_strategy::dynamic:
        return std::make_unique<Dynamic>(first_flights, chunk_size);
    }
    throw std::invalid_argument("unknown parallel strategy");
}

std::chrono::nanoseconds thread_cpu_time();

struct branch_sample {
    int32_t flight_id;
    std::chrono::steady_clock::time_point start;
    std::chrono::steady_clock::time_point finish;
    std::chrono::nanoseconds cpu_time;
};

search_result search_worker(
    const flight_index& index,
    const flight_index::flights_by_airport& flights_to,
    const query& query,
    Strategy& strategy,
    std::size_t worker,
    std::vector<branch_sample>* samples
) {
    search_result result;
    result.hits.reserve(top_size + 1);
    std::vector<route> pending;

    while (const auto flights = strategy.next(worker)) {
        const auto start = samples ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const auto cpu_start = samples ? thread_cpu_time() : std::chrono::nanoseconds{};
        for (const auto* flight : *flights) {
            if (flight->to == query.to) {
                ++result.count;
                add_hit_and_update_top(result, route{}.extended_by(*flight));
            } else if (max_flights_per_route > 1 && flight->to != query.from) {
                pending.push_back(route{}.extended_by(*flight));
            }
        }
        search_pending(index, flights_to, query, pending, result);
        if (samples) {
            const auto cpu_time = thread_cpu_time() - cpu_start;
            const auto finish = std::chrono::steady_clock::now();
            samples->push_back({flights->front()->id, start, finish, cpu_time});
        }
    }
    return result;
}

std::chrono::nanoseconds thread_cpu_time() {
#ifdef CLOCK_THREAD_CPUTIME_ID
    std::timespec time{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0) {
        throw std::system_error(errno, std::generic_category(), "cannot measure thread CPU time");
    }
    return std::chrono::seconds(time.tv_sec) + std::chrono::nanoseconds(time.tv_nsec);
#else
    throw std::runtime_error("thread CPU time is unavailable on this platform");
#endif
}

search_result run_search_threads(
    std::size_t thread_count,
    const auto& search,
    std::vector<std::chrono::nanoseconds>* worker_times,
    const std::function<void()>& cancel = {}
) {
    std::vector<search_result> partial_results(thread_count);
    std::vector<std::exception_ptr> errors(thread_count);
    std::vector<std::thread> threads;
    threads.reserve(thread_count);
    if (worker_times) {
        worker_times->resize(thread_count);
    }
    const auto join_threads = [&] {
        for (auto& thread : threads) {
            thread.join();
        }
    };
    const auto work = [&](std::size_t worker) {
        try {
            const auto start = worker_times ? thread_cpu_time() : std::chrono::nanoseconds{};
            partial_results[worker] = search(worker);
            if (worker_times) {
                (*worker_times)[worker] = thread_cpu_time() - start;
            }
        } catch (...) {
            errors[worker] = std::current_exception();
            if (cancel) {
                cancel();
            }
        }
    };

    try {
        for (std::size_t worker = 0; worker < thread_count; ++worker) {
            threads.emplace_back(work, worker);
        }
    } catch (...) {
        if (cancel) {
            cancel();
        }
        join_threads();
        throw;
    }
    join_threads();

    search_result result;
    result.hits.reserve(top_size + 1);
    for (std::size_t worker = 0; worker < thread_count; ++worker) {
        if (errors[worker]) {
            std::rethrow_exception(errors[worker]);
        }
        const auto& partial = partial_results[worker];
        result.count += partial.count;
        for (const auto& hit : partial.hits) {
            add_hit_and_update_top(result, hit);
        }
    }
    return result;
}

search_result search_parallel_schedule_by_first_flight(
    const flight_index& index,
    const query& query,
    std::size_t thread_count,
    parallel_strategy mode,
    std::size_t chunk_size,
    std::vector<std::chrono::nanoseconds>* worker_times,
    std::vector<std::vector<branch_sample>>* branch_times
) {
    const auto* flights_to = index.find_flights_to(query.to);
    if (query.from == query.to || !flights_to) {
        return {};
    }

    const int32_t day_start = query.day * 1440;
    const auto first_flights = find_flights_from_in_window(index.flights_by_from, query.from, day_start, day_start + 1439);
    if (first_flights.empty()) {
        return {};
    }

    thread_count = std::min(thread_count, first_flights.size());
    const auto strategy = make_strategy(mode, first_flights, thread_count, chunk_size);
    if (branch_times) {
        branch_times->resize(thread_count);
        for (auto& samples : *branch_times) {
            samples.reserve(first_flights.size());
        }
    }
    const auto search = [&](std::size_t worker) {
        return search_worker(index, *flights_to, query, *strategy, worker, branch_times ? &(*branch_times)[worker] : nullptr);
    };
    return run_search_threads(thread_count, search, worker_times);
}

class pending_stack {
    std::vector<route> pending_{1};
    std::size_t active_ = 0;
    bool cancelled_ = false;
    std::mutex mutex_;
    std::condition_variable changed_;

  public:
    bool take(std::vector<route>& batch, std::size_t chunk_size) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] {
            return cancelled_ || !pending_.empty() || active_ == 0;
        });
        if (cancelled_ || pending_.empty()) {
            return false;
        }

        const auto count = std::min(chunk_size, pending_.size());
        batch.assign(pending_.rbegin(), pending_.rbegin() + count);
        pending_.resize(pending_.size() - count);
        ++active_;
        return true;
    }

    void complete(const std::vector<route>& continuations) {
        bool wake_workers = false;
        {
            std::lock_guard lock(mutex_);
            if (!cancelled_ && !continuations.empty()) {
                wake_workers = pending_.empty();
                pending_.insert(pending_.end(), continuations.begin(), continuations.end());
            }
            --active_;
            wake_workers = wake_workers || (active_ == 0 && pending_.empty());
        }
        if (wake_workers) {
            changed_.notify_all();
        }
    }

    void cancel() {
        {
            std::lock_guard lock(mutex_);
            cancelled_ = true;
        }
        changed_.notify_all();
    }
};

search_result search_parallel_schedule_by_pending(
    const flight_index& index,
    const query& query,
    std::size_t thread_count,
    std::size_t chunk_size,
    std::vector<std::chrono::nanoseconds>* worker_times
) {
    const auto* flights_to = index.find_flights_to(query.to);
    if (query.from == query.to || !flights_to) {
        return {};
    }

    pending_stack pending;
    const auto search = [&](std::size_t) {
        search_result result;
        result.hits.reserve(top_size + 1);
        std::vector<route> batch;
        std::vector<route> continuations;
        while (pending.take(batch, chunk_size)) {
            for (const auto& current : batch) {
                search_route(index, *flights_to, query, current, continuations, result);
            }
            pending.complete(continuations);
            continuations.clear();
        }
        return result;
    };
    const auto cancel = [&] {
        pending.cancel();
    };
    return run_search_threads(thread_count, search, worker_times, cancel);
}

void print_result(std::size_t query_number, const query& q, const search_result& result, int64_t elapsed_ms) {
    std::cout << 'Q' << query_number << ' ' << q.from << ' ' << q.to << ' ' << q.day
              << " count=" << result.count << " ms=" << elapsed_ms << '\n';

    for (const auto& hit : result.hits) {
        std::cout << "  " << hit.price << ' ' << hit.duration() << ' ';

        for (std::size_t i = 0; i < hit.count; ++i) {
            if (i != 0) {
                std::cout << '-';
            }
            std::cout << hit.flights[i]->id;
        }
        std::cout << '\n';
    }
}

std::vector<query> read_queries(const lab3::schedule& schedule, const std::string& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot open " + path);
    }

    std::unordered_set<std::string_view> airport_codes;
    for (int32_t id = 0; id < schedule.n_airports; ++id) {
        airport_codes.emplace(schedule.airport_code(id));
    }

    std::vector<query> queries;
    std::string line;
    for (std::size_t line_number = 1; std::getline(input, line); ++line_number) {
        std::istringstream row(line);
        row >> std::ws;
        if (row.eof()) {
            continue;
        }

        query q;
        if (!(row >> q.from >> q.to >> q.day) || q.day < 0 || q.day > 6 || !(row >> std::ws).eof()) {
            throw std::runtime_error(path + ":" + std::to_string(line_number) + ": expected FROM TO DAY (0-6)");
        }

        const bool known_from = airport_codes.contains(q.from);
        if (!known_from || !airport_codes.contains(q.to)) {
            const auto& unknown_code = known_from ? q.to : q.from;
            throw std::runtime_error(path + ":" + std::to_string(line_number) + ": unknown airport code " + unknown_code);
        }
        queries.push_back(q);
    }
    if (input.bad()) {
        throw std::runtime_error("cannot read " + path);
    }
    return queries;
}

bool parse_positive_size(std::string_view argument, std::size_t& value) {
    const auto* end = argument.data() + argument.size();
    const auto parsed = std::from_chars(argument.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value > 0;
}

int main(int argc, char* argv[]) {
    const std::string_view last_arg = argc > 4 ? argv[argc - 1] : "";
    const bool measure_workers = last_arg == "--worker-times";
    const bool measure_branches = last_arg == "--branch-times";
    if (measure_workers || measure_branches) {
        --argc;
    }
    const std::string_view searcher_type = argc >= 4 ? argv[3] : "sequential";
    const bool by_first_flight = searcher_type == "parallel-by-first-flight";
    const bool by_pending = searcher_type == "parallel-by-pending";
    const bool parallel = by_first_flight || by_pending;
    if (argc < 3 || (parallel && argc < 5) || (by_first_flight && argc > 7) || (by_pending && argc > 6) ||
        (!parallel && (searcher_type != "sequential" || argc > 4 || measure_workers || measure_branches))) {
        std::cerr << "usage: " << argv[0] << " <schedule.bin> <queries.txt> [sequential]\n"
                  << "       " << argv[0] << " <schedule.bin> <queries.txt> parallel-by-first-flight <threads> "
                  << "[chunks|round-robin|dynamic] [chunk_size]\n"
                  << "       " << argv[0] << " <schedule.bin> <queries.txt> parallel-by-pending <threads> [chunk_size]\n"
                  << "chunk_size is supported by dynamic and parallel-by-pending.\n"
                  << "Diagnostics: --worker-times for either parallel mode; --branch-times for dynamic with chunk_size 1.\n";
        return 2;
    }

    std::size_t thread_count = 0;
    if (parallel && !parse_positive_size(argv[4], thread_count)) {
        std::cerr << "thread count must be a positive integer\n";
        return 2;
    }

    auto strategy = parallel_strategy::chunks;
    if (by_first_flight && argc >= 6) {
        const std::string_view name = argv[5];
        if (name == "round-robin") {
            strategy = parallel_strategy::round_robin;
        } else if (name == "dynamic") {
            strategy = parallel_strategy::dynamic;
        } else if (name != "chunks") {
            std::cerr << "unknown first-flight strategy: " << name << ", expected chunks, round-robin or dynamic\n";
            return 2;
        }
    }
    std::size_t chunk_size = 1;
    if (by_first_flight && argc == 7 && strategy != parallel_strategy::dynamic) {
        std::cerr << "only the dynamic first-flight strategy accepts a chunk size\n";
        return 2;
    }
    const int chunk_arg = by_pending ? 5 : 6;
    if (parallel && argc > chunk_arg && !parse_positive_size(argv[chunk_arg], chunk_size)) {
        std::cerr << "chunk size must be a positive integer\n";
        return 2;
    }
    if (measure_branches && (!by_first_flight || strategy != parallel_strategy::dynamic || chunk_size != 1)) {
        std::cerr << "--branch-times requires parallel-by-first-flight with dynamic and a chunk size of 1\n";
        return 2;
    }

    try {
        const auto schedule = lab3::schedule::open(argv[1]);
        std::cerr << "loaded " << schedule.n_flights << " flights\n";

        const auto queries = read_queries(schedule, argv[2]);
        std::cerr << "loaded " << queries.size() << " queries\n";

        const auto index_start = std::chrono::steady_clock::now();
        const flight_index index(schedule);
        const auto index_elapsed = std::chrono::steady_clock::now() - index_start;
        const auto index_ms = std::chrono::duration_cast<std::chrono::milliseconds>(index_elapsed).count();
        std::cerr << "built flight index in " << index_ms << " ms\n";

        for (std::size_t i = 0; i < queries.size(); ++i) {
            const auto& q = queries[i];
            std::vector<std::chrono::nanoseconds> worker_times;
            std::vector<std::vector<branch_sample>> branch_times;
            auto* times = measure_workers ? &worker_times : nullptr;
            const auto start = std::chrono::steady_clock::now();
            search_result result;
            if (by_pending) {
                result = search_parallel_schedule_by_pending(index, q, thread_count, chunk_size, times);
            } else if (by_first_flight) {
                auto* samples = measure_branches ? &branch_times : nullptr;
                result = search_parallel_schedule_by_first_flight(index, q, thread_count, strategy, chunk_size, times, samples);
            } else {
                result = search_sequential(index, q);
            }
            const auto elapsed = std::chrono::steady_clock::now() - start;
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
            print_result(i + 1, q, result, elapsed_ms);
            std::cout.flush();
            for (std::size_t worker = 0; worker < worker_times.size(); ++worker) {
                const auto milliseconds = std::chrono::duration<double, std::milli>(worker_times[worker]).count();
                std::cerr << "worker_cpu_ms Q" << i + 1 << ' ' << worker + 1 << ' ' << milliseconds << '\n';
            }
            for (std::size_t worker = 0; worker < branch_times.size(); ++worker) {
                for (const auto& sample : branch_times[worker]) {
                    const auto begin_ms = std::chrono::duration<double, std::milli>(sample.start - start).count();
                    const auto end_ms = std::chrono::duration<double, std::milli>(sample.finish - start).count();
                    const auto cpu_ms = std::chrono::duration<double, std::milli>(sample.cpu_time).count();
                    std::cerr << "branch_times Q" << i + 1 << ' ' << worker + 1 << ' ' << sample.flight_id << ' '
                              << begin_ms << ' ' << end_ms << ' ' << cpu_ms << '\n';
                }
            }
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
