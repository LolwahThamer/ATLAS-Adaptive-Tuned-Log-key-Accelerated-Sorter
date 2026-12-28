# ATLAS: An Adaptive Tuned Log-key Accelerated Sorter for High-Scale Processing

[![tests](https://github.com/LolwahThamer/ATLAS-Adaptive-Tuned-Log-key-Accelerated-Sorter/actions/workflows/tests.yml/badge.svg)](https://github.com/LolwahThamer/ATLAS-Adaptive-Tuned-Log-key-Accelerated-Sorter/actions/workflows/tests.yml)

ATLAS is a stable C++17 radix sort for the integer keys found in logs, such as timestamps, IPv4 addresses and user IDs. A millisecond timestamp is stored in 64 bits, but within one day only 27 of them matter. ATLAS works that out before it starts and skips the rest.

**[Race it against std::sort in your browser](https://lolwahthamer.github.io/ATLAS-Adaptive-Tuned-Log-key-Accelerated-Sorter/)**

[![The bits of eight timestamps: 37 of 64 are skipped, and 27 are sorted in three passes](docs/preview.png)](https://lolwahthamer.github.io/ATLAS-Adaptive-Tuned-Log-key-Accelerated-Sorter/)

## Results

Median time in milliseconds for 10 million keys, on one thread of an Intel Core Ultra 7 265K:

| Input | `std::sort` | `std::stable_sort` | LSD radix sort | ATLAS | vs `std::sort` | vs LSD |
|---|---:|---:|---:|---:|---:|---:|
| Timestamps, one day | 569.8 | 692.5 | 226.9 | **97.0** | 5.87× | 2.34× |
| User IDs | 279.6 | 392.7 | 98.1 | **47.0** | 5.95× | 2.09× |
| IPv4 addresses | 532.9 | 638.3 | 78.0 | **57.5** | 9.27× | 1.36× |
| Random 32-bit | 554.6 | 653.5 | 63.2 | **60.8** | 9.12× | 1.04× |
| Random 64-bit | 566.2 | 692.5 | 197.7 | **186.5** | 3.04× | 1.06× |

Across all sizes, the best result was 10.95× against `std::sort` (100,000 random 32-bit keys) and 4.12× against LSD radix sort (10,000 timestamps). The full output is in [`results/`](results).

## Usage

Add `src/atlas.h` and `src/atlas.cpp` to your project.

```cpp
#include "atlas.h"

std::vector<uint64_t> timestamps = load();
atlas::sort(timestamps);

// Sort records by one field: each item holds a key and the record's index.
std::vector<atlas::Item32> items = {{3232235786u, 0}, {167772161u, 1}};
atlas::sort(items);
```

It accepts `uint32_t` and `uint64_t` keys, as vectors or as a pointer and a length. Equal keys keep their order.

## How it works

LSD radix sort reads the array twice in every pass and always goes through every digit. ATLAS makes five changes:

1. **Small and sorted inputs.** Tiny inputs use insertion sort, and inputs up to 2,048 keys use `std::stable_sort`. An input that is already sorted returns after one read.
2. **Range reduction.** It subtracts the smallest key when that saves a pass. A 256-key sample avoids the full scan when it can't help.
3. **Digit width.** The width (up to 13 bits) depends on the number of keys and on how many bits are left to sort.
4. **One-scan histograms.** One read of the array counts the digits for all passes.
5. **Trivial passes.** A pass is skipped when every key has the same digit.

These techniques were already known. The project combines them in one portable sort that needs no tuning at run time, and measures what each one adds.

## Build and run

```bash
g++ -std=c++17 -O2 -o bench src/bench.cpp src/atlas.cpp
./bench quick        # also: main, ablation, tune, small

g++ -std=c++17 -O2 -o test_atlas tests/test_atlas.cpp src/atlas.cpp
./test_atlas
```

The tests compare ATLAS with `std::sort` and `std::stable_sort` on every key range from 1 to 64 bits, edge cases such as empty and constant inputs, and every combination of its switches.

To rebuild the browser version, run `pip install ziglang` and then `web/build.sh`.

```
src/       ATLAS, and the benchmark with its LSD radix sort
tests/     correctness and stability tests
results/   saved benchmark output
web/       WebAssembly wrapper around the same C++ code
docs/      the interactive page, served by GitHub Pages
```

## Limitations

- At 1,000 keys ATLAS is slower than plain radix sort. The 2,048-key limit for `std::stable_sort` is too high, and lowering it is the first thing to fix.
- On random keys there are no bits to skip, so the gain over radix sort is small.
- It needs a buffer as large as the input and uses one thread.
- The thresholds were chosen on one machine, and all inputs were synthetic.

## Authors

Lolwah Thamer Alenezi, Nourah Almutairi and Farah Alhayek. Built for CCS 501 at Abdullah Al Salem University, 2026.
