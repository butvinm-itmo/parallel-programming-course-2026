#include "airline_client.hpp"
#include "schedule.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

using namespace std::chrono_literals;

int main(int argc, char* argv[]) {
    if (argc != 4) {
        std::cerr << "usage: " << argv[0] << " <data directory> <mock port> <samples>\n";
        return 2;
    }

    try {
        const std::string data = argv[1];
        const int port = std::stoi(argv[2]);
        const int samples = std::stoi(argv[3]);
        if (samples <= 0 || port < 1 || port > 65535) {
            throw std::invalid_argument("invalid port or number of samples");
        }

        const auto schedule = lab3::schedule::open(data + "/schedule.bin");
        std::ifstream searches(data + "/searches.txt");
        if (!searches) {
            throw std::runtime_error("cannot open searches.txt");
        }

        std::vector<lab3::price_key> keys;
        std::size_t search_count = 0;
        for (std::string line; std::getline(searches, line);) {
            const auto bar = line.find('|');
            if (bar == std::string::npos) {
                continue;
            }
            auto routes = line.substr(bar + 1);
            std::replace(routes.begin(), routes.end(), '-', ' ');
            std::istringstream ids(routes);
            std::unordered_set<std::string> seen;
            for (int32_t id; ids >> id;) {
                auto key = schedule.get(id).key();
                if (seen.insert(key.str()).second) {
                    keys.push_back(std::move(key));
                }
            }
            ++search_count;
        }
        if (keys.empty()) {
            throw std::runtime_error("no price keys in searches.txt");
        }

        lab3::airline_client client("127.0.0.1", static_cast<unsigned short>(port));
        std::mt19937 rng(42);
        std::uniform_int_distribution<std::size_t> pick(0, keys.size() - 1);
        std::chrono::steady_clock::duration total{};
        int ok = 0;
        constexpr uint64_t first_search_id = 1ULL << 32;
        for (int i = 0; i < samples; ++i) {
            const auto& key = keys[pick(rng)];
            const auto begin = std::chrono::steady_clock::now();
            const auto answer = client.get(key, first_search_id + i, 285ms);
            total += std::chrono::steady_clock::now() - begin;
            ok += answer.ok();
        }

        std::cout << "samples,ok,mean_get_ms,keys_per_search\n"
                  << samples << ',' << ok << ','
                  << std::chrono::duration<double, std::milli>(total).count() / samples << ','
                  << static_cast<double>(keys.size()) / search_count << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
