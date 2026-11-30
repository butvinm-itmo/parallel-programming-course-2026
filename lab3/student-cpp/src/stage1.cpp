#include "schedule.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <ranges>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct query {
    std::string from, to;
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
    const flight_index::flights_by_airport& flights_by_from, std::string_view from, int32_t departure_begin, int32_t departure_end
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

search_result search_sequential(const flight_index& index, const query& query) {
    search_result result;
    const auto* flights_to = index.find_flights_to(query.to);
    if (query.from == query.to || !flights_to) {
        return result;
    }
    result.hits.reserve(top_size + 1);
    const int32_t day_start = query.day * 1440;

    std::vector<route> pending(1);
    while (!pending.empty()) {
        const auto route = pending.back();
        pending.pop_back();

        const auto* last = route.count == 0 ? nullptr : route.flights[route.count - 1];
        const auto& from = last ? last->to : query.from;
        const int32_t departure_begin = last ? last->arr + 60 : day_start;
        const int32_t departure_end = last ? last->arr + 360 : day_start + 1439;

        if (route.count + 1 == max_flights_per_route) {
            const auto flights_to_query_to = find_flights_from_in_window(*flights_to, from, departure_begin, departure_end);

            result.count += flights_to_query_to.size();

            const int32_t price_limit = result.hits.size() == top_size
                                            ? result.hits.back().price - route.price
                                            : std::numeric_limits<int32_t>::max();

            for (const auto* flight : flights_to_query_to) {
                if (flight->base_price <= price_limit) {
                    add_hit_and_update_top(result, route.extended_by(*flight));
                }
            }
        } else {
            const auto flights_in_window = find_flights_from_in_window(index.flights_by_from, from, departure_begin, departure_end);
            for (const auto* flight : flights_in_window) {
                if (flight->to == query.to) {
                    ++result.count;
                    add_hit_and_update_top(result, route.extended_by(*flight));
                } else if (flight->to != query.from && !route.visits(flight->to)) {
                    pending.push_back(route.extended_by(*flight));
                }
            }
        }
    }
    return result;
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

int main(int argc, char* argv[]) {
    if (argc < 3 || argc > 4) {
        std::cerr << "usage: " << argv[0] << " <schedule.bin> <queries.txt> [sequential]\n";
        return 2;
    }

    const std::string_view searcher_type = argc == 4 ? argv[3] : "sequential";
    if (searcher_type != "sequential") {
        std::cerr << "unknown searcher type: " << searcher_type << ", expected on of the following: sequential\n";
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
            const auto start = std::chrono::steady_clock::now();
            const auto result = search_sequential(index, q);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
            print_result(i + 1, q, result, elapsed_ms);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
