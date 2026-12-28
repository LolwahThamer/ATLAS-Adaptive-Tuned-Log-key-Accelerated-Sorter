#ifndef ATLAS_H
#define ATLAS_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace atlas {

struct Stats {
    unsigned range_bits = 0;      // R = bit width of (max - min)
    unsigned digit_bits = 0;      // b = digit width used
    unsigned passes_planned = 0;  // p = ceil(R / b)
    unsigned passes_run = 0;      // passes not skipped as trivial
    bool small_path = false;      // insertion sort was used
    bool early_exit = false;      // input was already sorted
};

// Switches for tuning and for the ablation study. The defaults are ATLAS;
// turning features off gives the simpler variants measured in the report.
struct Options {
    unsigned bmax = 0;          // 0 = choose from n; otherwise force max digit width
    bool small_path = true;     // insertion sort for small n
    bool early_exit = true;     // return at once on sorted input
    bool range_reduce = true;   // sort on key - min instead of the full key
    bool skip_trivial = true;   // skip passes where all keys share the digit
};

// A key with the position of its record, for sorting records by one field.
struct Item32 { uint32_t key; uint32_t id; };
struct Item64 { uint64_t key; uint32_t id; };

// ---- Sorting ----
void sort(uint32_t* a, std::size_t n, Stats* st = nullptr);
void sort(uint64_t* a, std::size_t n, Stats* st = nullptr);
void sort(Item32* a, std::size_t n, Stats* st = nullptr);
void sort(Item64* a, std::size_t n, Stats* st = nullptr);

void sort(std::vector<uint32_t>& v, Stats* st = nullptr);
void sort(std::vector<uint64_t>& v, Stats* st = nullptr);
void sort(std::vector<Item32>& v, Stats* st = nullptr);
void sort(std::vector<Item64>& v, Stats* st = nullptr);

// Same, with switches (for tuning / ablation).
void sort_tuned(uint32_t* a, std::size_t n, const Options& opt, Stats* st = nullptr);
void sort_tuned(uint64_t* a, std::size_t n, const Options& opt, Stats* st = nullptr);

// ---- Parameters (measured on the test machine; see the report) ----
// Largest n that uses insertion sort: 48 for 32-bit keys, 64 for 64-bit keys.
std::size_t small_threshold(unsigned key_bits);
// Maximum digit width for n keys: 8 below 4,096, 11 below 2^22, 13 above.
unsigned max_digit_bits(std::size_t n);

// The insertion sort ATLAS uses for small n (exposed for the benchmark).
void insertion_sort(uint32_t* a, std::size_t n);
void insertion_sort(uint64_t* a, std::size_t n);

}  // namespace atlas

#endif  // ATLAS_H
