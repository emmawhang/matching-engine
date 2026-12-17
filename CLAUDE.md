# Project: High-Performance Exchange Matching Engine

- C++20, CMake (>= 3.20), GoogleTest via FetchContent, Python for data generation/plots, GitHub Actions CI.
- Prices are integer ticks (`int64_t`). Never use floating point for prices or quantities.
- Strict, deterministic price-time priority. No wall-clock time inside the engine; use sequence numbers.
- Correctness before optimization. After every change: build, then run `ctest`.
- Never invent benchmark numbers. Only report measured output, and always state the machine it ran on.
- Minimal dependencies. Public headers in `include/me/`, sources in `src/`.
- Explain design decisions and complexity in comments/docs so they can be defended in interviews.

## Build
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```
