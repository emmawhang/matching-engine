#!/usr/bin/env bash
# Reproduce the README benchmark numbers on your own machine.
#   ./scripts/run_benchmarks.sh            # 1M events per scenario, 7 throughput runs
#   EVENTS=200000 RUNS=3 ./scripts/run_benchmarks.sh
set -euo pipefail
cd "$(dirname "$0")/.."

EVENTS=${EVENTS:-1000000}
RUNS=${RUNS:-7}

cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DME_BUILD_TESTS=OFF -DME_BUILD_BENCH=ON >/dev/null
cmake --build build-bench -j

mkdir -p data bench_results
python3 tools/gen_orders.py -n "$EVENTS" -s 42 -o data/orders_default.csv
python3 tools/gen_orders.py -n "$EVENTS" -s 7 --target-live 200000 -o data/orders_deep.csv

echo "== machine"; (lscpu 2>/dev/null | grep -E "Model name|^CPU\(s\)") || sysctl -n machdep.cpu.brand_string || true
echo "== default scenario"
./build-bench/me_bench data/orders_default.csv --runs "$RUNS" \
  --latency-out bench_results/latency_default.csv --json bench_results/default.json
echo "== deep-book scenario"
./build-bench/me_bench data/orders_deep.csv --runs "$RUNS" \
  --latency-out bench_results/latency_deep.csv --json bench_results/deep.json

if python3 -c "import matplotlib, numpy" 2>/dev/null; then
  python3 tools/plot_bench.py \
    --scenario "default (~4k resting)=bench_results/latency_default.csv" \
    --scenario "deep (~80k resting)=bench_results/latency_deep.csv" --outdir docs
fi
