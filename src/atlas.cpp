#include "atlas.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace atlas {

// ---------------------------------------------------------------------
//  Parameters
// ---------------------------------------------------------------------

// Insertion sort at or below this size (measured crossover, `bench small`).
std::size_t small_threshold(unsigned key_bits) { return key_bits <= 32 ? 48 : 64; }

// Maximum digit width as a function of n (measured with `bench tune`).
// A b-bit digit costs 2^b counters to clear and prefix-sum per pass, and the
// scatter writes to 2^b places at once. While 2^b is not well below n, the
// counters cost more than the pass they save, so digits stay at 8 bits.
// From 4,096 keys, 11-bit digits win (3 passes instead of 4 for 32-bit keys).
// For very large n, 13-bit digits remove one more pass for 64-bit keys.
unsigned max_digit_bits(std::size_t n) {
    if (n < (std::size_t(1) << 12)) return 8;   // n < 4,096
    if (n < (std::size_t(1) << 22)) return 11;  // n < 4,194,304
    return 13;
}

// Digit width ATLAS actually uses, given the R bits it has to sort.
// max_digit_bits(n) above stays as the n-only rule that `bench tune` sweeps.
// R <= 32: at most 10-bit digits (<= 1,024 buckets). For R = 25..32 that is
//   4 x 8 bits, so uniform 32-bit keys avoid the 2,048-bucket scatter and the
//   odd-pass copy; narrow ranges still save passes (R = 17 -> 2 x 9 bits,
//   R = 27 -> 3 x 9 bits).
// R > 32: 8 bits until n reaches 2^22, then max_digit_bits(n) (13 bits).
unsigned plan_digit_bits(std::size_t n, unsigned R) {
    if (n < (std::size_t(1) << 12)) return 8;
    if (R <= 32) return 10;
    if (n < (std::size_t(1) << 22)) return 8;
    return max_digit_bits(n);
}

namespace {  // internal helpers, not visible outside this file

// Key of an element: the value itself, or the .key field of an item.
inline uint32_t key_of(uint32_t x) { return x; }
inline uint64_t key_of(uint64_t x) { return x; }
inline uint32_t key_of(const Item32& x) { return x.key; }
inline uint64_t key_of(const Item64& x) { return x.key; }

template <class T>
using KeyT = decltype(key_of(std::declval<const T&>()));

// Stable: an element only moves past strictly larger keys.
template <class T>
void insertion_sort_t(T* a, std::size_t n) {
    for (std::size_t i = 1; i < n; ++i) {
        T x = a[i];
        const auto kx = key_of(x);
        std::size_t j = i;
        while (j > 0 && kx < key_of(a[j - 1])) {
            a[j] = a[j - 1];
            --j;
        }
        a[j] = x;
    }
}

template <class K>
unsigned bit_width(K x) {
    unsigned w = 0;
    while (x) { ++w; x >>= 1; }
    return w;
}

// Histograms of all P digits in one read of the input. The P counter updates
// are expanded at compile time (fold over an index sequence): a plain
// `for d < P` loop is not fully unrolled by GCC at -O2, and the unrolled form
// is about 2x faster on the test machine.
template <class K, std::size_t... D>
inline void count_digits(std::size_t* hist, K k, std::size_t B, unsigned b, K mask,
                         std::index_sequence<D...>) {
    ((++hist[D * B + ((k >> (D * b)) & mask)]), ...);
}

template <unsigned P, class T, class K>
void histograms(const T* a, std::size_t n, K mn, unsigned b, std::size_t* hist) {
    const std::size_t B = std::size_t(1) << b;
    const K mask = static_cast<K>(B - 1);
    for (std::size_t i = 0; i < n; ++i)
        count_digits(hist, static_cast<K>(key_of(a[i]) - mn), B, b, mask, std::make_index_sequence<P>{});
}

template <class T, class K>
void histograms_any(const T* a, std::size_t n, K mn, unsigned b, unsigned p, std::size_t* hist) {
    switch (p) {
        case 1: return histograms<1>(a, n, mn, b, hist);
        case 2: return histograms<2>(a, n, mn, b, hist);
        case 3: return histograms<3>(a, n, mn, b, hist);
        case 4: return histograms<4>(a, n, mn, b, hist);
        case 5: return histograms<5>(a, n, mn, b, hist);
        case 6: return histograms<6>(a, n, mn, b, hist);
        case 7: return histograms<7>(a, n, mn, b, hist);
        case 8: return histograms<8>(a, n, mn, b, hist);
        default: {  // only reached with very narrow forced digits (tuning)
            const std::size_t B = std::size_t(1) << b;
            const K mask = static_cast<K>(B - 1);
            for (std::size_t i = 0; i < n; ++i) {
                const K k = static_cast<K>(key_of(a[i]) - mn);
                for (unsigned d = 0; d < p; ++d) ++hist[d * B + ((k >> (d * b)) & mask)];
            }
        }
    }
}

// Min and max with four independent accumulators (breaks the dependency
// chain; about 2.5x faster than the naive loop on the test machine).
template <class T, class K>
void min_max(const T* a, std::size_t n, K& mn, K& mx) {
    K m0 = key_of(a[0]), m1 = m0, m2 = m0, m3 = m0, x0 = m0, x1 = m0, x2 = m0, x3 = m0;
    std::size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const K k0 = key_of(a[i]), k1 = key_of(a[i + 1]), k2 = key_of(a[i + 2]), k3 = key_of(a[i + 3]);
        m0 = std::min(m0, k0); m1 = std::min(m1, k1); m2 = std::min(m2, k2); m3 = std::min(m3, k3);
        x0 = std::max(x0, k0); x1 = std::max(x1, k1); x2 = std::max(x2, k2); x3 = std::max(x3, k3);
    }
    for (; i < n; ++i) { const K k = key_of(a[i]); m0 = std::min(m0, k); x0 = std::max(x0, k); }
    mn = std::min(std::min(m0, m1), std::min(m2, m3));
    mx = std::max(std::max(x0, x1), std::max(x2, x3));
}

template <class T>
void atlas_sort(T* a, std::size_t n, const Options& opt, Stats* st) {
    using K = KeyT<T>;
    constexpr unsigned W = sizeof(K) * 8;
    Stats s;

    // (1) tiny inputs
    if (n < 2 || (opt.small_path && n <= small_threshold(W))) {
        s.small_path = true;
        insertion_sort_t(a, n);
        if (st) *st = s;
        return;
    }

    if (opt.small_path && n <= 2048) {
        s.small_path = true;
        std::stable_sort(a, a + n, [](const T& lhs, const T& rhs) {
            return key_of(lhs) < key_of(rhs);
        });
        if (st) *st = s;
        return;
    }

    // (2) sortedness check: stops at the first descent, so it costs almost
    //     nothing on unsorted input and one read on sorted input.
    if (opt.early_exit) {
        std::size_t i = 1;
        while (i < n && !(key_of(a[i]) < key_of(a[i - 1]))) ++i;
        if (i == n) { s.early_exit = true; if (st) *st = s; return; }
    }

    // (3) ~256 evenly spaced samples. The true range is at least the sample
    //     range, so if the sample already needs more than W - 4 bits, neither
    //     min/max nor range reduction can save a pass: skip the full scan.
    K smn = key_of(a[0]), smx = smn;
    const std::size_t step = n >= 256 ? n / 256 : 1;
    for (std::size_t i = step; i < n; i += step) {
        const K k = key_of(a[i]);
        smn = std::min(smn, k); smx = std::max(smx, k);
    }

    K mn = 0;
    unsigned R = W, bmax;
    if (bit_width(static_cast<K>(smx - smn)) > W - 4) {
        bmax = opt.bmax ? opt.bmax : plan_digit_bits(n, R);
    } else {
        // read 1: min and max of the keys
        K mx;
        min_max(a, n, mn, mx);
        if (opt.early_exit && mn == mx) { s.early_exit = true; if (st) *st = s; return; }

        // (4) plan: R bits to sort, p passes of b balanced bits each.
        //     Without range reduction ATLAS sorts the full key width (ablation).
        const unsigned R_raw = opt.range_reduce ? bit_width(mx) : W;
        const unsigned bmax_raw = opt.bmax ? opt.bmax : plan_digit_bits(n, R_raw);
        R = R_raw; bmax = bmax_raw;
        if (opt.range_reduce) {
            const unsigned R_red = bit_width(static_cast<K>(mx - mn));
            const unsigned bmax_red = opt.bmax ? opt.bmax : plan_digit_bits(n, R_red);
            const unsigned p_raw = (R_raw + bmax_raw - 1) / bmax_raw;
            const unsigned p_red = R_red ? (R_red + bmax_red - 1) / bmax_red : 0;
            if (p_red < p_raw) { R = R_red; bmax = bmax_red; }   // offset pays off
            else mn = 0;                                         // same passes: no offset
        } else {
            mn = 0;
        }
    }
    if (R == 0) { if (st) *st = s; return; }               // all keys equal
    const unsigned p = (R + bmax - 1) / bmax;
    const unsigned b = (R + p - 1) / p;                    // balanced, b <= bmax
    const std::size_t B = std::size_t(1) << b;             // buckets per pass
    const K mask = static_cast<K>(B - 1);
    s.range_bits = R; s.digit_bits = b; s.passes_planned = p;

    // (5) read 2: histograms of every pass in a single read of the input
    std::vector<std::size_t> hist(std::size_t(p) * B, 0);
    histograms_any(a, n, mn, b, p, hist.data());

    // (6) scatter passes, skipping trivial ones
    std::vector<T> buf(n);
    T* src = a;
    T* dst = buf.data();
    const K first = static_cast<K>(key_of(a[0]) - mn);
    for (unsigned d = 0; d < p; ++d) {
        std::size_t* h = &hist[d * B];
        const unsigned shift = d * b;
        // Trivial pass: all n keys fall in one bucket. A stable counting sort
        // would return the input unchanged, so skip it.
        if (opt.skip_trivial && h[(first >> shift) & mask] == n) continue;
        ++s.passes_run;

        // exclusive prefix sum -> starting position of each bucket
        std::size_t sum = 0;
        for (std::size_t j = 0; j < B; ++j) { std::size_t c = h[j]; h[j] = sum; sum += c; }

        // stable scatter
        for (std::size_t i = 0; i < n; ++i) {
            const K k = static_cast<K>(key_of(src[i]) - mn);
            dst[h[(k >> shift) & mask]++] = src[i];
        }
        std::swap(src, dst);
    }

    if (src != a)  // odd number of passes run: result is in the buffer
        std::copy(src, src + n, a);
    if (st) *st = s;
}

}  // namespace

void sort(uint32_t* a, std::size_t n, Stats* st) { atlas_sort(a, n, Options{}, st); }
void sort(uint64_t* a, std::size_t n, Stats* st) { atlas_sort(a, n, Options{}, st); }
void sort(Item32* a, std::size_t n, Stats* st) { atlas_sort(a, n, Options{}, st); }
void sort(Item64* a, std::size_t n, Stats* st) { atlas_sort(a, n, Options{}, st); }

void sort(std::vector<uint32_t>& v, Stats* st) { sort(v.data(), v.size(), st); }
void sort(std::vector<uint64_t>& v, Stats* st) { sort(v.data(), v.size(), st); }
void sort(std::vector<Item32>& v, Stats* st) { sort(v.data(), v.size(), st); }
void sort(std::vector<Item64>& v, Stats* st) { sort(v.data(), v.size(), st); }

void sort_tuned(uint32_t* a, std::size_t n, const Options& opt, Stats* st) { atlas_sort(a, n, opt, st); }
void sort_tuned(uint64_t* a, std::size_t n, const Options& opt, Stats* st) { atlas_sort(a, n, opt, st); }

void insertion_sort(uint32_t* a, std::size_t n) { insertion_sort_t(a, n); }
void insertion_sort(uint64_t* a, std::size_t n) { insertion_sort_t(a, n); }

}  // namespace atlas

// =====================================================================
//  Standalone Benchmark (5 Input Distributions)
// =====================================================================

#ifdef ATLAS_STANDALONE

namespace gen {

struct Zipf {
    std::vector<double> cdf;
    Zipf(std::size_t m, double s) : cdf(m) {
        double acc = 0;
        for (std::size_t i = 0; i < m; ++i) cdf[i] = (acc += 1.0 / std::pow(double(i + 1), s));
        for (auto& c : cdf) c /= acc;
    }
    template <class R> std::size_t operator()(R& rng) const {
        double u = std::uniform_real_distribution<double>(0, 1)(rng);
        return std::lower_bound(cdf.begin(), cdf.end(), u) - cdf.begin();
    }
};

std::vector<uint32_t> uniform32(std::size_t n, uint64_t seed) {
    std::mt19937_64 r(seed);
    std::vector<uint32_t> v(n);
    for (auto& x : v) x = static_cast<uint32_t>(r());
    return v;
}

std::vector<uint32_t> ipv4(std::size_t n, uint64_t seed) {
    std::mt19937_64 r(seed);
    std::vector<uint32_t> nets;
    nets.push_back((192u << 24) | (168u << 16));
    for (uint32_t b = 0; b < 16; ++b) nets.push_back((10u << 24) | (b << 16));
    nets.push_back((172u << 24) | (16u << 16));
    while (nets.size() < 64) nets.push_back(static_cast<uint32_t>(r()) & 0xFFFF0000u);
    Zipf z(nets.size(), 1.0);
    std::vector<uint32_t> v(n);
    for (auto& x : v) x = nets[z(r)] | static_cast<uint32_t>(r() & 0xFFFF);
    return v;
}

std::vector<uint32_t> user_ids(std::size_t n, uint64_t seed) {
    std::mt19937_64 r(seed);
    static const Zipf z(100000, 1.1);
    std::vector<uint32_t> v(n);
    for (auto& x : v) x = static_cast<uint32_t>(1 + z(r));
    return v;
}

std::vector<uint64_t> timestamps_day(std::size_t n, uint64_t seed) {
    std::mt19937_64 r(seed);
    const uint64_t base = 1767225600000ull, day = 86400000ull;
    std::vector<uint64_t> v(n);
    for (auto& x : v) x = base + r() % day;
    return v;
}

std::vector<uint64_t> uniform64(std::size_t n, uint64_t seed) {
    std::mt19937_64 r(seed);
    std::vector<uint64_t> v(n);
    for (auto& x : v) x = r();
    return v;
}

}  // namespace gen

template <typename Key, typename GenFn>
void run_atlas_bench(const std::string& dist_name, GenFn generator, std::size_t n) {
    std::vector<Key> keys = generator(n, 42);

    atlas::Stats st{};
    const auto start = std::chrono::steady_clock::now();
    atlas::sort(keys, &st);
    const auto end = std::chrono::steady_clock::now();

    const double ms = std::chrono::duration<double, std::milli>(end - start).count();
    const bool sorted = std::is_sorted(keys.begin(), keys.end());

        std::cout << dist_name << ',' << sizeof(Key) * 8 << ',' << n << ','
              << std::fixed << std::setprecision(3) << ms << ','
              << (sorted ? "PASS" : "FAIL") << std::endl;
}

int main() {
    std::cout << "Input,Key_bits,N,Time_ms,Sorted" << std::endl;
    for (std::size_t n : {1000, 10000, 100000, 1000000, 10000000}) {
        run_atlas_bench<std::uint32_t>("uniform32", gen::uniform32, n);
        run_atlas_bench<std::uint32_t>("ipv4", gen::ipv4, n);
        run_atlas_bench<std::uint32_t>("user_ids", gen::user_ids, n);
        run_atlas_bench<std::uint64_t>("timestamps_day", gen::timestamps_day, n);
        run_atlas_bench<std::uint64_t>("uniform64", gen::uniform64, n);
    }
    return 0;
}
#endif
