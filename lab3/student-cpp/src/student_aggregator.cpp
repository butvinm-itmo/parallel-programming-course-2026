#include "aggregator.hpp"
#include "airline_client.hpp"
#include "schedule.hpp"

#include <algorithm>
#include <boost/asio/experimental/parallel_group.hpp>
#include <condition_variable>
#include <cstdio>
#include <list>
#include <map>
#include <mutex>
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
    explicit blocking_aggregator(lab3::kit& k) : kit_(k), slots_(k.limits) {
        const int pool_size = kit_.int_option("pool", 100);
        if (pool_size <= 0) {
            throw std::invalid_argument("pool must be positive");
        }
        workers_.reserve(pool_size);
        for (int i = 0; i < pool_size; ++i) {
            workers_.emplace_back([this](std::stop_token stop) {
                work(stop);
            });
        }
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(lab3::answer)> done) override {
        collect_prices(s, [s, done = std::move(done)](const auto& prices) {
            done(aggregate_answer(*s, prices));
        });
    }

  private:
    static constexpr auto answer_margin = 15ms;
    using prices_callback = std::function<void(const std::unordered_map<std::string, lab3::price_result>&)>;

    struct price_batch {
        std::shared_ptr<const lab3::search> search;
        std::unordered_map<std::string, lab3::price_result> prices;
        std::size_t remaining = 0;
        prices_callback done;
    };

    struct price_job {
        std::shared_ptr<price_batch> batch;
        lab3::price_key key;
        lab3::price_result* answer;
    };

    void collect_prices(
        std::shared_ptr<const lab3::search> s,
        prices_callback done
    ) {
        auto batch = std::make_shared<price_batch>();
        batch->search = std::move(s);
        batch->done = std::move(done);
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
        if (requests.empty()) {
            batch->done(batch->prices);
            return;
        }
        {
            std::lock_guard lock(mutex_);
            requests_.splice(requests_.end(), requests);
        }
        ready_.notify_all();
    }

    void work(std::stop_token stop) {
        while (true) {
            std::unique_lock lock(mutex_);
            auto next = requests_.end();
            const auto ready = ready_.wait(lock, stop, [&] {
                const auto now = lab3::clock::now();
                next = std::find_if(requests_.begin(), requests_.end(), [&](const price_job& req) {
                    return req.batch->search->deadline <= now + answer_margin || slots_.at(req.key.airline) > 0;
                });
                return next != requests_.end();
            });
            if (!ready) {
                return;
            }

            auto req = std::move(*next);
            requests_.erase(next);

            auto& slots = slots_.at(req.key.airline);
            const auto timeout = std::chrono::duration_cast<std::chrono::nanoseconds>(req.batch->search->remaining()) - answer_margin;
            if (timeout > 0ns) {
                --slots;
            }
            lock.unlock();

            if (timeout > 0ns) {
                try {
                    const auto& search = *req.batch->search;
                    auto answer = kit_.client.get(req.key, search.id, timeout);
                    if (answer.k == lab3::price_result::kind::err) {
                        const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(search.remaining()) - answer_margin;
                        if (remaining > 0ns) {
                            answer = kit_.client.get(req.key, search.id, remaining);
                        }
                    }
                    *req.answer = std::move(answer);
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
                ready_.notify_one();
            }
            if (last) {
                try {
                    req.batch->done(req.batch->prices);
                } catch (const boost::system::system_error& error) {
                    std::fprintf(stderr, "search %llu completion: %s\n", static_cast<unsigned long long>(req.batch->search->id), error.what());
                }
            }
        }
    }

    lab3::kit& kit_;
    std::map<std::string, int> slots_;
    std::mutex mutex_;
    std::condition_variable_any ready_;
    std::list<price_job> requests_;
    std::vector<std::jthread> workers_;
};

LAB3_REGISTER("blocking", blocking_aggregator);

namespace asio = boost::asio;

class async_aggregator : public lab3::aggregator {
  public:
    explicit async_aggregator(lab3::kit& k) : kit_(k) {
        for (const auto& [airline, limit] : kit_.limits) {
            slots_[airline].available = limit;
        }
        worker_ = std::jthread([this] {
            io_.run();
        });
    }

    ~async_aggregator() override {
        work_.reset();
        worker_.join();
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(lab3::answer)> done) override {
        asio::post(io_, [this, s = std::move(s), done = std::move(done)]() mutable {
            collect_prices(std::move(s), std::move(done));
        });
    }

  private:
    static constexpr auto answer_margin = 15ms;

    struct price_batch {
        std::shared_ptr<const lab3::search> search;
        std::unordered_map<std::string, lab3::price_result> prices;
        std::size_t remaining = 0;
        std::function<void(lab3::answer)> done;
    };

    struct slot_waiter {
        asio::steady_timer& timer;
        bool has_slot = false;
    };

    struct airline_slots {
        int available = 0;
        std::list<slot_waiter*> waiting;
    };

    void collect_prices(
        std::shared_ptr<const lab3::search> s,
        std::function<void(lab3::answer)> done
    ) {
        auto batch = std::make_shared<price_batch>();
        batch->search = std::move(s);
        batch->done = std::move(done);
        std::vector<std::pair<lab3::price_key, lab3::price_result*>> requests;
        for (const auto& route : batch->search->routes) {
            for (const auto& flight : route.flights) {
                auto key = flight.key();
                if (kit_.limit(key.airline) <= 0) {
                    continue;
                }
                auto [entry, inserted] = batch->prices.try_emplace(key.str());
                if (inserted) {
                    requests.emplace_back(std::move(key), &entry->second);
                }
            }
        }

        batch->remaining = requests.size();
        if (requests.empty()) {
            batch->done(aggregate_answer(*batch->search, batch->prices));
            return;
        }
        for (auto& [key, price] : requests) {
            asio::co_spawn(
                io_,
                get_price(std::move(key), *batch->search),
                [batch, price](std::exception_ptr error, lab3::price_result result) {
                    if (!error) {
                        *price = std::move(result);
                    }
                    if (--batch->remaining == 0) {
                        batch->done(aggregate_answer(*batch->search, batch->prices));
                    }
                }
            );
        }
    }

    asio::awaitable<bool> wait_for_slot(airline_slots& slots, asio::steady_timer& timer) {
        if (slots.available > 0) {
            --slots.available;
            co_return true;
        }

        slot_waiter waiter{timer};
        const auto queued = slots.waiting.insert(slots.waiting.end(), &waiter);
        boost::system::error_code error;
        co_await timer.async_wait(asio::redirect_error(asio::use_awaitable, error));
        if (!waiter.has_slot) {
            slots.waiting.erase(queued);
        }
        co_return waiter.has_slot;
    }

    void release_slot(airline_slots& slots) {
        if (slots.waiting.empty()) {
            ++slots.available;
            return;
        }
        auto& next = *slots.waiting.front();
        slots.waiting.pop_front();
        next.has_slot = true;
        next.timer.cancel();
    }

    asio::awaitable<lab3::price_result> get_price(lab3::price_key key, const lab3::search& s) {
        const auto deadline = s.deadline - answer_margin;
        if (lab3::clock::now() >= deadline) {
            co_return lab3::price_result{};
        }
        auto& slots = slots_.at(key.airline);
        asio::steady_timer timer(io_, deadline);
        if (!co_await wait_for_slot(slots, timer)) {
            co_return lab3::price_result{};
        }

        lab3::price_result result;
        try {
            if (lab3::clock::now() < deadline) {
                result = co_await get_until_deadline(key, s.id, timer);
                if (result.k == lab3::price_result::kind::err && lab3::clock::now() < deadline) {
                    result = co_await get_until_deadline(key, s.id, timer);
                }
            }
        } catch (const boost::system::system_error& error) {
            std::fprintf(stderr, "search %llu: %s\n", static_cast<unsigned long long>(s.id), error.what());
        }
        release_slot(slots);
        co_return result;
    }

    asio::awaitable<lab3::price_result> get_until_deadline(
        const lab3::price_key& key,
        uint64_t search_id,
        asio::steady_timer& timer
    ) {
        auto price_request = asio::co_spawn(io_, kit_.client.async_get(key, search_id), asio::deferred);
        auto timer_wait = timer.async_wait(asio::deferred);
        auto group = asio::experimental::make_parallel_group(std::move(price_request), std::move(timer_wait));
        auto [order, error, result, timer_error] = co_await group.async_wait(
            asio::experimental::wait_for_one(),
            asio::use_awaitable
        );
        if (error) {
            std::rethrow_exception(error);
        }
        co_return result;
    }

    lab3::kit& kit_;
    std::map<std::string, airline_slots> slots_;
    asio::io_context io_{1};
    asio::executor_work_guard<asio::io_context::executor_type> work_ = asio::make_work_guard(io_);
    std::jthread worker_;
};

LAB3_REGISTER("async", async_aggregator);

} // namespace
