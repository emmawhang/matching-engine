# High-Performance Exchange Matching Engine

[![CI](https://github.com/emmawhang/matching-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/emmawhang/matching-engine/actions/workflows/ci.yml)

A single-instrument limit order book and matching engine in modern C++20, with
deterministic **price-time priority**, limit and market orders, cancels, partial fills,
trade records and book snapshots. It is tested by differential fuzzing against a naive
reference implementation and benchmarked on reproducible synthetic order flow.

**Measured on a 2-vCPU Intel Xeon @ 2.10 GHz cloud VM (GCC 13.3, `-O3`):** about
**21 M events/s** on a realistic ~4k-order book, with a per-event latency of
**p50 90 ns / p99 237 ns**. See [Benchmarks](#benchmarks) for methodology and caveats.

---

## Contents
- [Features](#features)
- [Architecture](#architecture)
- [Data structures and complexity](#data-structures-and-complexity)
- [Matching algorithm](#matching-algorithm)
- [Design decisions and trade-offs](#design-decisions-and-trade-offs)
- [Build and run](#build-and-run)
- [Usage](#usage)
- [Testing strategy](#testing-strategy)
- [Benchmarks](#benchmarks)
- [Limitations and future work](#limitations-and-future-work)
- [Repository layout](#repository-layout)

## Features

| Requirement | Where |
|---|---|
| Separate bid / ask sides, sorted price levels | `include/me/order_book.hpp` |
| Limit orders (rest remainder), market orders (IOC remainder) | `OrderBook::submit` |
| Cancels in O(1) average | `OrderBook::cancel` |
| Partial fills of both maker and taker | `OrderBook::match` |
| Deterministic price-time priority | sequence numbers + FIFO levels |
| Integer tick prices, no floating point | `include/me/types.hpp` |
| Trade records and depth snapshots | `Trade`, `BookSnapshot` |
| Reproducible synthetic order streams | `tools/gen_orders.py` |
| Throughput + p50/p95/p99 latency benchmark | `bench/bench_engine.cpp` |
| Unit, edge-case and randomized differential tests | `tests/` (39 tests) |
| CMake + GitHub Actions (GCC/Clang × Release/ASan+UBSan) | `CMakeLists.txt`, `.github/workflows/ci.yml` |

The only external dependency is GoogleTest, used for the tests alone. The engine
uses just the standard library.

## Architecture

```mermaid
flowchart LR
    subgraph Input
        G[tools/gen_orders.py<br/>seeded synthetic flow] -->|events.csv| P[EventStream parser]
        U[Your code] -->|OrderRequest| OB
    end
    P -->|Event| OB[OrderBook]
    subgraph OB[OrderBook]
        direction TB
        V[validate] --> M[match vs. opposite side]
        M --> R[rest remainder<br/>limit only]
    end
    OB -->|Trade records| T[(trade buffer)]
    OB -->|ExecutionResult| U
    OB -->|BookSnapshot| S[market data / tests]
    T --> B[me_bench / me_replay]
```

Inside the book:

```mermaid
flowchart TB
    subgraph Index["index_: unordered_map&lt;OrderId, Order*&gt;"]
        I1["id 17 →"]:::idx
        I2["id 42 →"]:::idx
        I3["id 9 →"]:::idx
    end
    subgraph Asks["asks_: std::map&lt;Price, PriceLevel, less&gt;  (best = lowest)"]
        A1["10050 | qty 150 | 2 orders"] --> A2["10060 | qty 200 | 1 order"]
    end
    subgraph Bids["bids_: std::map&lt;Price, PriceLevel, greater&gt;  (best = highest)"]
        B1["10040 | qty 300 | 1 order"] --> B2["10030 | ..."]
    end
    A1 -.FIFO head.-> O1["Order 17<br/>qty 100, seq 1"] <--> O2["Order 42<br/>qty 50, seq 2"]
    I1 -.-> O1
    I2 -.-> O2
    classDef idx fill:#eef,stroke:#99c
```

Each `PriceLevel` holds an **intrusive doubly linked list** of `Order` nodes, oldest first,
plus its aggregate quantity and order count. Each `Order` stores its own `prev`/`next`
pointers and a back-pointer to its level, so a cancel goes from hash lookup to unlink
without searching. Order nodes come from an `ObjectPool` (chunked slabs with a free
list), so the hot path never calls `new`/`delete`.

## Data structures and complexity

*P* = number of price levels on a side, *F* = fills produced, *L* = levels emptied.

| Operation | Cost | How |
|---|---|---|
| Best bid / ask | **O(1)** | `map::begin()` |
| Add limit order (no cross) | **O(log P)** | `map::try_emplace` + O(1) list append + O(1) avg hash insert |
| Cancel | **O(1)** avg, plus O(log P) only if the level empties | hash lookup → unlink → free-list push |
| Match aggressive order | **O(F + L·log P)** | walk the head of the best level; erase emptied levels |
| Snapshot of depth *D* | **O(D)** | in-order walk of each map |
| Allocate / free order node | **O(1)** | pool free list |

Why each structure:

- **`std::map` (red-black tree) for price levels.** It keeps levels sorted, so the best
  price is always `begin()`. Inserting or erasing a level anywhere is O(log P), and
  references stay stable, so `Order::level` pointers never dangle. Real books have
  only tens to hundreds of active levels, so log P is small.
- **Intrusive FIFO per level.** This list *is* time priority: append at the tail on
  arrival, match from the head. `std::list` would also give O(1) unlink, but only if you
  stored iterators; intrusive pointers do the same job without a separate allocation
  per node. `std::deque`/`std::queue` cannot delete from the middle, so cancels would
  need lazy deletion (tombstones).
- **`std::unordered_map<OrderId, Order*>`.** Cancels arrive by order id, and this gives
  O(1) average lookup. It is pre-reserved to the expected order count to avoid
  rehashing on the hot path.
- **Object pool.** It removes allocator cost and fragmentation, and LIFO reuse hands
  back cache-warm nodes.

## Matching algorithm

```mermaid
flowchart TD
    A[submit order] --> V{valid?<br/>qty>0, price>0 for limit,<br/>id not live}
    V -- no --> RJ[REJECTED<br/>book unchanged]
    V -- yes --> L{opposite side non-empty<br/>AND best price crosses?}
    L -- yes --> F[fill against FIFO head<br/>at maker's price<br/>qty = min of both]
    F --> D{maker fully filled?}
    D -- yes --> X[unlink maker, erase id,<br/>release node;<br/>erase level if empty]
    D -- no --> Q
    X --> Q{incoming qty left?}
    Q -- yes --> L
    Q -- no --> FL[FILLED]
    L -- no --> T{order type}
    T -- market --> C[CANCELLED<br/>remainder discarded - IOC]
    T -- limit --> RS[rest remainder at tail of its level<br/>RESTING / PARTIALLY_FILLED]
```

Rules:

1. **Price priority.** A better price always trades first: lowest ask for buyers,
   highest bid for sellers.
2. **Time priority.** At equal price, the earliest arrival trades first. Arrival order
   is a book-assigned sequence number, never a wall clock, so replays are bit-for-bit
   deterministic.
3. **Trades print at the maker's (resting) price.** An aggressive order that crosses
   gets the price improvement.
4. **A partially filled maker keeps its place** at the head of the queue.
5. **Crossing check.** A buy limit crosses asks with price ≤ its limit, and a sell limit
   crosses bids with price ≥ its limit. Market orders cross every price.
6. **Validation happens before any state change.** A duplicate id that would have
   crossed still produces no trades.

## Design decisions and trade-offs

| Decision | Alternative | Why this choice |
|---|---|---|
| Integer ticks (`int64_t`) | `double` prices | Exact equality and ordering. With floats, `0.1+0.2 != 0.3` can split one level into two and break priority. |
| `std::map` for levels | Flat array indexed by tick | An array gives O(1) everywhere and is the fastest option when the price band is bounded and known (common in HFT). A tree works for any price range, needs no rebasing when price drifts, and stays simple. This would be the first thing to swap in an optimisation pass. |
| `std::map` for levels | Sorted `std::vector` | A vector is more cache-friendly near the top, but inserting a new level mid-book costs O(P). |
| Intrusive list | `std::list` + iterator map | Same complexity, one fewer allocation per order, better locality. |
| `std::unordered_map` | Open-addressing flat map | The std map does one node allocation per insert and has pointer-chasing lookups; an open-addressing table would be faster. It's kept because it is standard and correct, and the deep-book cancel numbers below show this is where the time goes. |
| Sequence numbers | Timestamps | Deterministic, no clock syscalls, no ties. |
| Trades appended to caller's `std::vector` | Callback / event bus | Zero virtual calls, and the caller controls buffer reuse. A listener interface is easy to add on top. |
| Market remainder cancelled (IOC) | Resting market orders | Market orders have no price to rest at. This matches how most venues treat them. |
| Single-threaded book | Lock-based concurrent book | Real exchanges shard by instrument and run each book on one thread. Locks inside the book would add latency and nondeterminism. |

## Build and run

Requirements: a C++20 compiler (GCC ≥ 11, Clang ≥ 14, MSVC 2022), CMake ≥ 3.20, and
Python ≥ 3.8 for the generator. Plotting additionally needs `numpy` and `matplotlib`.

```bash
git clone https://github.com/emmawhang/matching-engine.git
cd matching-engine
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

CMake uses an installed GoogleTest if it finds one (e.g. `apt install libgtest-dev`).
Otherwise it downloads v1.15.2 automatically.

| CMake option | Default | Meaning |
|---|---|---|
| `ME_BUILD_TESTS` | ON | build `me_tests` |
| `ME_BUILD_BENCH` | ON | build `me_bench` |
| `ME_SANITIZE` | OFF | AddressSanitizer + UndefinedBehaviorSanitizer |
| `ME_NATIVE` | OFF | `-march=native` |

## Usage

### Library API

```cpp
#include "me/order_book.hpp"
using namespace me;

OrderBook book;
std::vector<Trade> trades;           // reused buffer; submit() appends to it

book.submit({1, Side::Sell, OrderType::Limit, 10050, 100}, trades);   // id, side, type, price (ticks), qty
book.submit({2, Side::Sell, OrderType::Limit, 10050,  50}, trades);
auto r = book.submit({5, Side::Buy, OrderType::Limit, 10055, 120}, trades);
// r.status == FILLED; trades: 100 @ 10050 vs order 1, then 20 @ 10050 vs order 2

book.cancel(2);                       // true if it was resting
auto top = book.snapshot(5);          // top 5 aggregated levels per side
```

### Example program (`./build/me_example`), real output

```
BUY 120 @ 10055 (limit):
  TRADE #1: taker 5 (BUY) x maker 1  100 @ 10050
  TRADE #2: taker 5 (BUY) x maker 2  20 @ 10050
  status=FILLED filled=120

SELL 500 (market):
  TRADE #3: taker 6 (SELL) x maker 4  300 @ 10040
  status=CANCELLED filled=300 cancelled=200
```

### Generating and replaying order flow

```bash
python3 tools/gen_orders.py -n 1000000 -s 42 -o data/orders.csv   # same seed => identical file
./build/me_replay data/orders.csv --quiet --depth 5               # summary + top of book
./build/me_replay data/orders.csv | head                          # TRADE,seq,taker,maker,side,price,qty
```

Event format, one per line (`#` starts a comment):

```
A,<id>,<B|S>,<L|M>,<price_ticks>,<qty>    # add limit/market order
C,<id>                                    # cancel
```

The generator models a mean-reverting mid price, limit orders placed a geometric
distance from the mid (10% aggressive, crossing the spread), 5% market orders,
heavy-tailed (Pareto) sizes, and cancels whose rate scales with resting size, so the
book stays stationary rather than growing or draining. Run
`python3 tools/gen_orders.py --help` for all knobs.

## Testing strategy

39 GoogleTest cases in four suites:

| Suite | What it proves |
|---|---|
| `OrderBookTest` + determinism (21) | Each matching rule in isolation: FIFO within a level, price beats time, maker-price execution, multi-level sweeps, partial fills on both sides, partially filled makers keep priority, market IOC behaviour, cancel at head / middle / tail, snapshot aggregation and depth, monotonic trade ids, determinism. |
| `EdgeCases` (12) | Zero / negative / `INT64_MIN` quantity, non-positive prices, duplicate live ids (rejected with no side effects), id reuse after an order leaves the book, extreme ids and prices, 2⁶⁰-lot quantities, emptied-and-recreated levels, a 1,000-level sweep, 100k pool recycle cycles. |
| `Randomized` (3) | **Differential testing.** 82 seeds × 3,000 random operations run through both the engine and `tests/reference_book.hpp`, a deliberately naive O(N)-scan book that is obviously correct by inspection. After *every* operation they must agree on the result, the exact trade sequence and the full snapshot, and the engine must satisfy structural invariants: book not crossed, levels strictly sorted, no empty levels, counts consistent. Three price regimes: narrow band, wide band, single price. |
| `EventStream` (3) | Parser accepts valid input (comments, CRLF) and rejects 7 kinds of malformed lines. |

**The randomized test catches real bugs.** To check this, I deliberately broke time
priority by matching from the queue *tail* instead of the head. All three randomized
suites failed immediately. Separately, the engine was cross-checked against the oracle
on the first 200,000 events of the actual benchmark stream with zero divergence.

CI runs the full suite on GCC and Clang, each in Release and in Debug with ASan+UBSan,
with warnings treated as errors (`-Wall -Wextra -Wpedantic -Wshadow -Wconversion
-Wsign-conversion`).

## Benchmarks

### Methodology

1. Generate 1M events with a fixed seed. Two scenarios:
   - **default** (`-s 42`): stationary book of about 4k resting orders, 1-tick spread.
   - **deep** (`-s 7 --target-live 200000`): about 81k resting orders, to show how the
     engine behaves as the working set outgrows the CPU caches.
2. Parse the whole file into memory first. Parsing is never timed.
3. Do one untimed warm-up replay.
4. **Throughput:** 7 full replays, each on a fresh book, timed with one pair of clock
   reads around the event loop. Book construction is **not** timed. Each book starts
   with the default sizing hint (64k orders) and grows its pool and index as needed,
   so the deep scenario pays for growth inside the timed region, as a live engine
   would. Report median, min and max events/s. Every run is checked to produce the
   same trade count as the warm-up (determinism).
5. **Latency:** one more replay with `std::chrono::steady_clock` read around every
   single event. Report percentiles by nearest rank. The clock-read pair itself costs
   about 27 ns on this machine; that cost is **included, not subtracted**, so true
   latencies are slightly lower.
6. "Event" means one add (limit or market, including all fills it causes) or one
   cancel. Producing `Trade` records is inside the timed region.

Reproduce everything, plots included, with one command:

```bash
./scripts/run_benchmarks.sh
```

### Results

**Machine:** cloud VM, 2 vCPU Intel Xeon @ 2.10 GHz, 4 MiB L2, Linux 6.18, GCC 13.3,
`-O3 -DNDEBUG`, no `-march=native`, single thread, no core pinning. This is a shared
virtualised host, so expect better and steadier numbers on a dedicated machine.

| Scenario | Resting orders | Trades | Throughput (median of 7) | p50 | p95 | p99 | p99.9 |
|---|---|---|---|---|---|---|---|
| default | ~4,160 | 275,165 | **21.1 M ev/s** (19.8–22.7) | 90 ns | 145 ns | 237 ns | 538 ns |
| deep | ~81,186 | 308,003 | **11.9 M ev/s** (10.4–12.6) | 107 ns | 302 ns | 466 ns | 1,023 ns |

By event type (p50 / p99, ns):

| Scenario | limit | market | cancel |
|---|---|---|---|
| default | 93 / 245 | 93 / 398 | 86 / 191 |
| deep | 98 / 377 | 105 / 641 | 175 / 498 |

**Run-to-run variation.** Across three separate benchmark invocations, the median
throughput ranged 19.7–21.1 M ev/s (default) and 10.9–11.9 M ev/s (deep). p50 stayed
within 86–90 ns (default) and 107–113 ns (deep), and p99 within 212–237 ns (default)
and 418–468 ns (deep). Max latency varies from about 0.2 ms to 2 ms between runs. That
is scheduler and VM preemption (plus occasional pool growth / rehash in the deep book),
not steady-state matching, so max values are left out of the table.
The raw output of the reported run is in `bench_results/*.json`.

![Latency percentiles](docs/latency_percentiles.png)

![Latency by event type](docs/latency_by_type.png)

### Reading the results

- **The median moves only modestly (90 → 107 ns) when the book is 20× deeper.** Most
  events touch only the top of book, and the tree's O(log P) depth grows slowly.
- **Cancels get about 2× slower in the deep book (p50 86 → 175 ns).** This is the
  likely bottleneck. With about 81k live orders, the 64-byte order nodes alone are
  about 5 MB, and the `unordered_map` adds its own nodes and buckets on top. That
  exceeds the 4 MiB L2, so a cancel of a random, older order is typically a cache
  miss on the hash node and another on the order node.
  Limit adds, which mostly land near the warm top of book, are unaffected at p50.
  The next optimisation would be an open-addressing hash map storing pool indices
  instead of pointers, to cut pointer chasing.
- **Market orders have the fattest tail.** One market order can sweep several levels
  and erase them from the tree, so its cost scales with fills (*F*), as expected.
- **Throughput is better than 1 / mean latency suggests** (47 ns/event vs. a 96 ns mean
  in the default scenario). Part of the gap is the ~27 ns per-event clock-read
  overhead. The rest is that, without a clock read between events, an out-of-order
  CPU overlaps the tail of one event with the start of the next. Latency is the
  per-event, serialized number; throughput is the pipelined one. Both are reported
  because a trading system cares about both.
- **A methodology bug I caught and fixed:** the first version of the benchmark built
  a book pre-sized for 1M orders *inside* the throughput timer. That construction
  alone took ~80 ms of a ~126 ms run, so the figure mostly measured allocation and
  understated matching throughput by about 2.7×. Construction is now excluded and the
  sizing hint is realistic.

## Limitations and future work

- Single instrument and single thread; no network gateway, persistence or recovery.
- No self-trade prevention, order modify (cancel/replace), stop orders, or
  FOK/post-only flags. These are natural extensions of `submit`.
- Order ids must be unique among *live* orders only, and may be reused after an order
  leaves the book.
- Likely optimisations, in order of expected payoff: an open-addressing id map; an
  array-of-levels book for a bounded tick band; binary event input instead of CSV for
  larger replays; `rdtsc`-based timing to shrink measurement overhead; core pinning for
  steadier tails.

## Repository layout

```
include/me/       public headers: types, object pool, order book, event stream
src/              order_book.cpp, event_stream.cpp
apps/             me_example (API walkthrough), me_replay (replay a CSV stream)
bench/            me_bench: throughput + latency percentiles
tests/            GoogleTest suites + naive reference_book.hpp oracle
tools/            gen_orders.py (synthetic flow), plot_bench.py (charts)
scripts/          run_benchmarks.sh (one-command reproduction)
docs/             benchmark plots
bench_results/    JSON summaries of the reported run
.github/workflows CI: GCC/Clang × Release/ASan+UBSan, generator + benchmark smoke test
```
