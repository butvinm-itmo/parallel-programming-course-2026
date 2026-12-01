// Your stage 2 solution. Run: ./run.sh --impl student --rate 100
#include "aggregator.hpp"
#include "airline_client.hpp"
#include "schedule.hpp"

#include <stdexcept>
using namespace std::chrono_literals;

namespace {

class blocking_aggregator : public lab3::aggregator {
  public:
    explicit blocking_aggregator(lab3::kit& k) : kit_(k) {
    }

    void search(std::shared_ptr<const lab3::search> s, std::function<void(lab3::answer)> done) override {
        std::vector<lab3::answer::route_result> results;
        for (const auto &r : s->routes) {
            lab3::answer::route_result result{ .price = 0};
            bool some_unpriced = false;
            bool some_no_seats = false;
            
            for (const auto &f : r.flights) {
                const auto key = lab3::price_key(f.airline, f.from, f.to, f.day());

                const auto timeout = std::chrono::duration_cast<std::chrono::nanoseconds>(s->remaining()) - 5ms;

                if (timeout > 0ns) {
                    std::stop_source stop;
                    auto res = kit_.client.get(key, s->id, timeout, stop.get_token());

                    if (res.ok()) {
                        int32_t price = res.price_of(f.id);
                        if (price == -1) {
                            some_no_seats = true;
                            break;
                        } else {
                            result.price += price;
                        }
                    } else {
                        some_unpriced = true;
                    }
                } else {
                    some_unpriced = true;
                    break;
                }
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
        done(lab3::answer::of(*s, results));
    }

  private:
    lab3::kit& kit_;
};

LAB3_REGISTER("blocking", blocking_aggregator);

} // namespace
