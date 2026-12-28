// Browser build of the benchmark. It reuses the input generators and the LSD
// radix sort from bench.cpp, and the same atlas.cpp as the native build.
// Build with web/build.sh.
#define main bench_main
#include "../src/bench.cpp"
#undef main

namespace {
std::vector<u32> in32, work32;
std::vector<u64> in64, work64;
bool wide = false;
atlas::Stats stats;

template <class K>
void run_sort(int alg, std::vector<K>& v) {
    if (alg == 0) std::sort(v.begin(), v.end());
    else if (alg == 1) lsd_radix_sort(v.data(), v.size());
    else atlas::sort(v, &stats);
}
}  // namespace

#define EXPORT(name) extern "C" __attribute__((export_name(#name)))

// 0 = timestamps, 1 = user IDs, 2 = IPv4, 3 = uniform 32-bit, 4 = uniform 64-bit
EXPORT(generate) void generate(int input, unsigned n, unsigned seed) {
    wide = input == 0 || input == 4;
    in32 = {}; in64 = {}; work32 = {}; work64 = {};
    switch (input) {
        case 0: in64 = gen::timestamps_day(n, seed); break;
        case 1: in32 = gen::user_ids(n, seed); break;
        case 2: in32 = gen::ipv4(n, seed); break;
        case 3: in32 = gen::uniform32(n, seed); break;
        default: in64 = gen::uniform64(n, seed); break;
    }
}

// Called before each timed run, so copying the input is not part of the time.
EXPORT(reset) void reset() { if (wide) work64 = in64; else work32 = in32; }

// 0 = std::sort, 1 = LSD radix sort, 2 = ATLAS
EXPORT(run) void run(int alg) { if (wide) run_sort(alg, work64); else run_sort(alg, work32); }

EXPORT(is_sorted) int is_sorted() {
    return wide ? std::is_sorted(work64.begin(), work64.end()) : std::is_sorted(work32.begin(), work32.end());
}

EXPORT(range_bits) unsigned range_bits() { return stats.range_bits; }
EXPORT(digit_bits) unsigned digit_bits() { return stats.digit_bits; }
EXPORT(passes_run) unsigned passes_run() { return stats.passes_run; }

// Values shown on the page: element i of the input, and the smallest key.
EXPORT(key) u64 key(unsigned i) { return wide ? in64[i] : in32[i]; }
EXPORT(min_key) u64 min_key() {
    return wide ? *std::min_element(in64.begin(), in64.end()) : *std::min_element(in32.begin(), in32.end());
}
