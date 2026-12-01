#include "aggregator.hpp"
#include "airline_client.hpp"
#include "schedule.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <list>
#include <map>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace {

using namespace std::chrono_literals;

lab3::answer aggregate_answer(const lab3::search& s, const std::unordered_map<std::string, lab3::price_result>& prices) {
    std::vector<lab3::answer::route_result> results;
    results.reserve(s.routes.size());
    for (const auto& route : s.routes) {
        lab3::answer::route_result result{.price = 0};
        bool some_unpriced = false;
        bool some_no_seats = false;

        for (const auto& flight : route.flights) {
            const auto entry = prices.find(flight.key().str());
            if (entry == prices.end() || !entry->second.ok()) {
                some_unpriced = true;
                continue;
            }
            const auto price = entry->second.price_of(flight.id);
            if (price == -1) {
                some_no_seats = true;
                break;
            }
            result.price += price;
        }
        if (some_no_seats) {
            result.st = lab3::answer::status::no_seats;
        } else if (some_unpriced) {
            result.st = lab3::answer::status::unpriced;
        } else {
            result.st = lab3::answer::status::priced;
        }
        results.push_back(result);
    }
    return lab3::answer::of(s, std::move(results));
}

class blocking_aggregator : public lab3::aggregator {
  public:
    explicit blocking_aggregator(lab3::kit& k) : kit_(k), available_slots_(k.limits) {
        const int pool_size = kit_.int_option("pool", 100);
        const int search_pool_size = kit_.int_option("search-pool", 32);
        if (pool_size <= 0 || search_pool_size <= 0) {
            throw std::invalid_argument("pool and search-pool must be positive");
        }
        price_workers_.reserve(pool_size);
        for (int i = 0; i < pool_size; ++i) {
            price_workers_.emplace_back([this](std::stop_token stop) {
                work_prices(stop);
            });
        }
        search_workers_.reserve(search_pool_size);
        for (int i = 0; i < search_pool_size; ++i) {
            search_workers_.emplace_back([this](std::stop_token stop) {
                work_searches(stop);
            });
        }
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(lab3::answer)> done) override {
        {
            std::lock_guard lock(search_mutex_);
            searches_.push({std::move(s), std::move(done)});
        }
        search_ready_.notify_one();
    }

  private:
    static constexpr auto answer_margin = 15ms;

    struct search_job {
        std::shared_ptr<const lab3::search> search;
        std::function<void(lab3::answer)> done;
    };

    struct price_batch {
        std::shared_ptr<const lab3::search> search;
        std::unordered_map<std::string, lab3::price_result> prices;
        std::size_t remaining = 0;
        std::condition_variable done;
    };

    struct price_job {
        std::shared_ptr<price_batch> batch;
        lab3::price_key key;
        lab3::price_result* answer;
    };

    void work_searches(std::stop_token stop) {
        while (true) {
            std::unique_lock lock(search_mutex_);
            if (!search_ready_.wait(lock, stop, [this] {
                    return !searches_.empty();
                })) {
                return;
            }
            auto job = std::move(searches_.front());
            searches_.pop();
            lock.unlock();

            lab3::answer answer;
            try {
                auto prices = collect_prices(job.search);
                answer = aggregate_answer(*job.search, prices);
            } catch (const std::exception& error) {
                std::fprintf(stderr, "search %llu: %s\n", static_cast<unsigned long long>(job.search->id), error.what());
                answer.routes.resize(job.search->routes.size());
            }
            try {
                job.done(std::move(answer));
            } catch (const boost::system::system_error& error) {
                std::fprintf(stderr, "search %llu completion: %s\n", static_cast<unsigned long long>(job.search->id), error.what());
            }
        }
    }

    std::unordered_map<std::string, lab3::price_result> collect_prices(std::shared_ptr<const lab3::search> s) {
        auto batch = std::make_shared<price_batch>();
        batch->search = std::move(s);
        std::list<price_job> requests;
        for (const auto& route : batch->search->routes) {
            for (const auto& flight : route.flights) {
                auto key = flight.key();
                auto [entry, inserted] = batch->prices.try_emplace(key.str());
                if (inserted) {
                    if (kit_.limit(key.airline) <= 0) {
                        continue;
                    }
                    requests.push_back({batch, std::move(key), &entry->second});
                }
            }
        }
        batch->remaining = requests.size();
        if (!requests.empty()) {
            std::unique_lock lock(price_mutex_);
            requests_.splice(requests_.end(), requests);
            price_ready_.notify_all();
            batch->done.wait(lock, [&] {
                return batch->remaining == 0;
            });
        }
        return std::move(batch->prices);
    }

    void work_prices(std::stop_token stop) {
        while (true) {
            std::unique_lock lock(price_mutex_);
            auto next = requests_.end();
            const auto ready = price_ready_.wait(lock, stop, [&] {
                const auto now = lab3::clock::now();
                next = std::find_if(requests_.begin(), requests_.end(), [&](const price_job& req) {
                    return req.batch->search->deadline <= now + answer_margin || available_slots_.at(req.key.airline) > 0;
                });
                return next != requests_.end();
            });
            if (!ready) {
                return;
            }
            auto req = std::move(*next);
            requests_.erase(next);
            auto& slots = available_slots_.at(req.key.airline);
            const auto timeout = std::chrono::duration_cast<std::chrono::nanoseconds>(req.batch->search->remaining()) - answer_margin;
            if (timeout > 0ns) {
                --slots;
            }
            lock.unlock();

            if (timeout > 0ns) {
                try {
                    *req.answer = kit_.client.get(req.key, req.batch->search->id, timeout);
                } catch (const boost::system::system_error& error) {
                    std::fprintf(stderr, "search %llu: %s\n", static_cast<unsigned long long>(req.batch->search->id), error.what());
                }
            }
            lock.lock();
            if (timeout > 0ns) {
                ++slots;
            }
            const bool last = --req.batch->remaining == 0;
            lock.unlock();
            if (timeout > 0ns) {
                price_ready_.notify_one();
            }
            if (last) {
                req.batch->done.notify_one();
            }
        }
    }

    lab3::kit& kit_;
    std::map<std::string, int> available_slots_;
    std::mutex price_mutex_;
    std::condition_variable_any price_ready_;
    std::list<price_job> requests_;
    std::mutex search_mutex_;
    std::condition_variable_any search_ready_;
    std::queue<search_job> searches_;
    std::vector<std::jthread> price_workers_;
    std::vector<std::jthread> search_workers_;
};

LAB3_REGISTER("blocking", blocking_aggregator);

} // namespace
