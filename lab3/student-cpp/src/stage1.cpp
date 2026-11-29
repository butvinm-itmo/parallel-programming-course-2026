#include "schedule.hpp"

#include <exception>
#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 3) {
        std::cerr << "usage: " << argv[0] << " <schedule.bin> [sequential]\n";
        return 2;
    }

    const std::string_view searcher_type = argc == 3 ? argv[2] : "sequential";
    if (searcher_type != "sequential") {
        std::cerr << "unknown searcher type: " << searcher_type << ", expected on of the following: sequential\n";
        return 2;
    }

    try {
        const auto schedule = lab3::schedule::open(argv[1]);
        std::cout << "loaded " << schedule.n_flights << " flights\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
