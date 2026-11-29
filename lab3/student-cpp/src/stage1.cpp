#include "schedule.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

struct query {
    std::string from, to;
    int day = 0;
};

struct search_result_hit {
    std::vector<lab3::flight> route;

    int32_t duration() const {
        return route.back().arr - route.front().dep;
    }

    int32_t price() const {
        int32_t p = 0;
        for (const auto& f : route) {
            p += f.base_price;
        }
        return p;
    }
};

struct search_result {
    std::vector<search_result_hit> hits;
};

search_result search_sequential(const lab3::schedule& schedule, const query& query) {
    search_result result;
    search_result_hit hit;

    std::string from = query.from;
    for (int32_t flight_id = 0; flight_id < schedule.n_flights; ++flight_id) {
        const auto flight = schedule.get(flight_id);
        if (flight.from != from) {
            continue;
        }

        hit.route.push_back(flight);
        if (flight.to == query.to) {
            break;
        }

        from = flight.to;
    }

    if (!hit.route.empty()) {
        result.hits.push_back(hit);
    }
    return result;
}

void print_result(std::size_t query_number, const query& q, const search_result& result, int64_t elapsed_ms) {
    std::cout << 'Q' << query_number << ' ' << q.from << ' ' << q.to << ' ' << q.day
              << " count=" << result.hits.size() << " ms=" << elapsed_ms << '\n';

    for (std::size_t i = 0; i < result.hits.size() && i < 10; ++i) {
        const auto& hit = result.hits[i];
        std::cout << "  " << hit.price() << ' ' << hit.duration() << ' ';

        const char* separator = "";
        for (const auto& flight : hit.route) {
            std::cout << separator << flight.id;
            separator = "-";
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

        const bool known_origin = airport_codes.contains(q.from);
        if (!known_origin || !airport_codes.contains(q.to)) {
            const auto& unknown_code = known_origin ? q.to : q.from;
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

        for (std::size_t i = 0; i < queries.size(); ++i) {
            const auto& q = queries[i];
            const auto start = std::chrono::steady_clock::now();
            const auto result = search_sequential(schedule, q);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
            print_result(i + 1, q, result, elapsed_ms);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
