#include "schedule.hpp"

#include <exception>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

struct query {
    std::string from, to;
    int day = 0;
};

std::vector<query> read_queries(const std::string& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot open " + path);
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
        const auto queries = read_queries(argv[2]);
        const auto schedule = lab3::schedule::open(argv[1]);
        std::cout << "loaded " << schedule.n_flights << " flights\n";
        std::cout << "loaded " << queries.size() << " queries\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
