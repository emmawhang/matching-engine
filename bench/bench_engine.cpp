// Throughput and latency benchmark.
//
//   me_bench <events.csv> [--runs N] [--latency-out lat.csv] [--json out.json]
//
// Methodology
// -----------
// 1. The whole event file is parsed into memory first; parsing is not timed.
// 2. Warm-up: one untimed replay to fault in pages and warm caches/branch
//    predictors.
// 3. Throughput: N independent replays, each on a fresh book, timing the whole
//    event loop with one pair of clock reads. Book construction is outside the
//    timed region (pre-sizing a book allocates and touches its node pool, which
//    is a one-off startup cost, not matching work). Reports median/min/max events/sec.
// 4. Latency: one more replay that reads std::chrono::steady_clock around every
//    single event. Reports p50/p90/p95/p99/p99.9/max overall and per event type.
//    The cost of the clock reads themselves is measured separately and reported
//    so readers can judge the resolution; it is NOT subtracted.
// 5. Trades are written into a reused vector that is cleared outside the timed
//    region, so the latency includes producing trade records but not unbounded
//    vector growth.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "me/event_stream.hpp"

using namespace me;
using Clock = std::chrono::steady_clock;

namespace {

enum class Kind { Limit, Market, Cancel };
constexpr const char* kKindNames[] = {"limit", "market", "cancel"};

Kind kind_of(const Event& e) {
  if (e.kind == Event::Kind::Cancel) return Kind::Cancel;
  return e.order.type == OrderType::Market ? Kind::Market : Kind::Limit;
}

struct Percentiles {
  std::size_t count{};
  double mean{};
  std::int64_t p50{}, p90{}, p95{}, p99{}, p999{}, max{};
};

Percentiles percentiles(std::vector<std::int64_t> v) {
  Percentiles p;
  if (v.empty()) return p;
  std::sort(v.begin(), v.end());
  // Nearest-rank percentile.
  auto at = [&](double q) {
    auto idx = static_cast<std::size_t>(q * static_cast<double>(v.size()));
    return v[std::min(idx, v.size() - 1)];
  };
  double sum = 0;
  for (auto x : v) sum += static_cast<double>(x);
  p.count = v.size();
  p.mean = sum / static_cast<double>(v.size());
  p.p50 = at(0.50);
  p.p90 = at(0.90);
  p.p95 = at(0.95);
  p.p99 = at(0.99);
  p.p999 = at(0.999);
  p.max = v.back();
  return p;
}

struct ReplayStats {
  std::size_t trades{};
  std::size_t accepted{};
  std::size_t resting_at_end{};
};

// The book is constructed by the caller, outside any timed region.
ReplayStats replay(OrderBook& book, const std::vector<Event>& events) {
  std::vector<Trade> trades;
  trades.reserve(1024);
  ReplayStats s;
  for (const auto& e : events) {
    if (apply(book, e, trades)) ++s.accepted;
    s.trades += trades.size();
    trades.clear();
  }
  s.resting_at_end = book.order_count();
  return s;
}

std::int64_t measure_clock_overhead_ns() {
  constexpr int kIters = 1'000'000;
  std::vector<std::int64_t> d(kIters);
  for (int i = 0; i < kIters; ++i) {
    const auto a = Clock::now();
    const auto b = Clock::now();
    d[static_cast<std::size_t>(i)] = std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count();
  }
  return percentiles(std::move(d)).p50;
}

void print_row(const char* name, const Percentiles& p) {
  std::printf("  %-8s n=%-9zu mean=%7.1f  p50=%5lld  p90=%5lld  p95=%5lld  p99=%6lld  p99.9=%6lld  max=%8lld\n",
              name, p.count, p.mean, static_cast<long long>(p.p50), static_cast<long long>(p.p90),
              static_cast<long long>(p.p95), static_cast<long long>(p.p99),
              static_cast<long long>(p.p999), static_cast<long long>(p.max));
}

void json_row(std::ostream& os, const char* name, const Percentiles& p, bool last) {
  os << "    \"" << name << "\": {\"count\": " << p.count << ", \"mean_ns\": " << p.mean
     << ", \"p50_ns\": " << p.p50 << ", \"p90_ns\": " << p.p90 << ", \"p95_ns\": " << p.p95
     << ", \"p99_ns\": " << p.p99 << ", \"p999_ns\": " << p.p999 << ", \"max_ns\": " << p.max
     << "}" << (last ? "\n" : ",\n");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: " << argv[0]
              << " <events.csv> [--runs N] [--latency-out lat.csv] [--json out.json]\n";
    return 2;
  }
  int runs = 5;
  std::string latency_out;
  std::string json_out;
  for (int i = 2; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--runs") && i + 1 < argc) runs = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--latency-out") && i + 1 < argc) latency_out = argv[++i];
    else if (!std::strcmp(argv[i], "--json") && i + 1 < argc) json_out = argv[++i];
  }

  const auto events = load_events(argv[1]);
  std::printf("events: %zu  (file: %s)\n", events.size(), argv[1]);

  // ---- warm-up
  ReplayStats ws;
  {
    OrderBook book;
    ws = replay(book, events);
  }
  std::printf("replay: accepted=%zu trades=%zu resting_at_end=%zu\n", ws.accepted, ws.trades,
              ws.resting_at_end);

  // ---- throughput
  std::vector<double> eps;
  for (int r = 0; r < runs; ++r) {
    OrderBook book;  // default sizing hint (64k orders); not timed
    const auto t0 = Clock::now();
    const auto s = replay(book, events);
    const auto t1 = Clock::now();
    if (s.trades != ws.trades) {
      std::cerr << "non-deterministic replay!\n";
      return 1;
    }
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    eps.push_back(static_cast<double>(events.size()) / secs);
  }
  std::sort(eps.begin(), eps.end());
  const double eps_median = eps[eps.size() / 2];
  std::printf("throughput over %d runs (events/sec): median=%.0f min=%.0f max=%.0f\n", runs,
              eps_median, eps.front(), eps.back());
  std::printf("  (book construction excluded; default 64k-order sizing hint, grows as needed)\n");

  // ---- per-event latency
  const auto clock_overhead = measure_clock_overhead_ns();
  OrderBook book;
  std::vector<Trade> trades;
  trades.reserve(1024);
  std::vector<std::int64_t> all(events.size());
  std::vector<std::int64_t> by_kind[3];
  for (std::size_t i = 0; i < events.size(); ++i) {
    const auto t0 = Clock::now();
    apply(book, events[i], trades);
    const auto t1 = Clock::now();
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
    all[i] = ns;
    by_kind[static_cast<int>(kind_of(events[i]))].push_back(ns);
    trades.clear();
  }

  if (!latency_out.empty()) {
    std::ofstream f(latency_out);
    f << "kind,ns\n";
    for (std::size_t i = 0; i < events.size(); ++i) {
      f << kKindNames[static_cast<int>(kind_of(events[i]))] << "," << all[i] << "\n";
    }
  }

  const auto p_all = percentiles(all);
  Percentiles p_kind[3];
  for (int k = 0; k < 3; ++k) p_kind[k] = percentiles(by_kind[k]);

  std::printf("per-event latency (ns, steady_clock; clock-read overhead p50=%lld ns, not subtracted)\n",
              static_cast<long long>(clock_overhead));
  print_row("all", p_all);
  for (int k = 0; k < 3; ++k) print_row(kKindNames[k], p_kind[k]);

  if (!json_out.empty()) {
    std::ofstream os(json_out);
    os << "{\n  \"events\": " << events.size() << ",\n  \"trades\": " << ws.trades
       << ",\n  \"runs\": " << runs << ",\n  \"throughput_eps\": {\"median\": " << eps_median
       << ", \"min\": " << eps.front() << ", \"max\": " << eps.back() << "},\n"
       << "  \"clock_overhead_ns\": " << clock_overhead << ",\n  \"latency\": {\n";
    json_row(os, "all", p_all, false);
    for (int k = 0; k < 3; ++k) json_row(os, kKindNames[k], p_kind[k], k == 2);
    os << "  }\n}\n";
  }
  return 0;
}
