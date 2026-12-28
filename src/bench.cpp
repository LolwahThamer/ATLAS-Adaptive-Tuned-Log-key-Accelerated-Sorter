#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "atlas.h"

using u32 = uint32_t;
using u64 = uint64_t;

// =====================================================================
//  Input generators (deterministic for a given seed)
// =====================================================================
namespace gen {

struct Zipf {  // Zipf(s) over {0..m-1}, rank 0 most frequent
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

std::vector<u32> uniform32(std::size_t n, u64 seed) {
    std::mt19937_64 r(seed);
    std::vector<u32> v(n);
    for (auto& x : v) x = static_cast<u32>(r());
    return v;
}

std::vector<u64> uniform64(std::size_t n, u64 seed) {
    std::mt19937_64 r(seed);
    std::vector<u64> v(n);
    for (auto& x : v) x = r();
    return v;
}

// IPv4 addresses: 64 /16 networks (private + random public), Zipf(1.0)
std::vector<u32> ipv4(std::size_t n, u64 seed) {
    std::mt19937_64 r(seed);
    std::vector<u32> nets;
    nets.push_back((192u << 24) | (168u << 16));
    for (u32 b = 0; b < 16; ++b) nets.push_back((10u << 24) | (b << 16));
    nets.push_back((172u << 24) | (16u << 16));
    while (nets.size() < 64) nets.push_back(static_cast<u32>(r()) & 0xFFFF0000u);
    Zipf z(nets.size(), 1.0);
    std::vector<u32> v(n);
    for (auto& x : v) x = nets[z(r)] | static_cast<u32>(r() & 0xFFFF);
    return v;
}

// Millisecond Unix timestamps from one day (from 2026-01-01 00:00 UTC),
// random order, as when logs from many machines are merged.
std::vector<u64> timestamps_day(std::size_t n, u64 seed) {
    std::mt19937_64 r(seed);
    const u64 base = 1767225600000ull, day = 86400000ull;
    std::vector<u64> v(n);
    for (auto& x : v) x = base + r() % day;
    return v;
}

// User IDs: 100,000 distinct IDs with Zipf(1.1) frequency (many duplicates).
std::vector<u32> user_ids(std::size_t n, u64 seed) {
    std::mt19937_64 r(seed);
    static const Zipf z(100000, 1.1);
    std::vector<u32> v(n);
    for (auto& x : v) x = static_cast<u32>(1 + z(r));
    return v;
}

}  // namespace gen

// =====================================================================
//  Strategy 1 reference: textbook LSD radix sort (8-bit digits, w/8
//  passes, one counting scan before every scatter).
// =====================================================================
template <class K>
void lsd_radix_sort(K* a, std::size_t n) {
    constexpr unsigned kBits = 8, kB = 1u << kBits, kPasses = sizeof(K) * 8 / kBits;
    if (n < 2) return;
    std::vector<K> buf(n);
    K* src = a;
    K* dst = buf.data();
    for (unsigned d = 0; d < kPasses; ++d) {
        const unsigned shift = d * kBits;
        std::size_t cnt[kB] = {0};
        for (std::size_t i = 0; i < n; ++i) ++cnt[(src[i] >> shift) & (kB - 1)];
        std::size_t sum = 0;
        for (unsigned j = 0; j < kB; ++j) { std::size_t c = cnt[j]; cnt[j] = sum; sum += c; }
        for (std::size_t i = 0; i < n; ++i) dst[cnt[(src[i] >> shift) & (kB - 1)]++] = src[i];
        std::swap(src, dst);
    }
    // kPasses is even (4 or 8), so the result is already back in a.
}

// =====================================================================
//  Timing
// =====================================================================
using clk = std::chrono::steady_clock;

static double ms_between(clk::time_point a, clk::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}
static double median(std::vector<double> t) {
    std::nth_element(t.begin(), t.begin() + t.size() / 2, t.end());
    return t[t.size() / 2];
}

volatile u64 g_sink;  // keeps the "copies only" loop from being optimised away

struct Result {
    std::string dist, alg;
    std::size_t n;
    unsigned width;
    double ms;
    bool has_stats;
    atlas::Stats st;
};
static std::vector<Result> g_results;

template <class K> using GenFn = std::vector<K> (*)(std::size_t, u64);
template <class K> using SortFn = std::function<void(std::vector<K>&)>;

template <class K>
struct Case {
    struct Alg { std::string name; SortFn<K> f; bool has_stats; atlas::Stats st; };
    std::string dist;
    std::size_t n;
    std::vector<std::vector<K>> pool;  // pool[0] is the representative input
    std::vector<Alg> algs;

    Case(const std::string& d, GenFn<K> g, std::size_t n_) : dist(d), n(n_) {
        std::size_t P = n >= 1000000 ? 1 : std::max<std::size_t>(16, (std::size_t(1) << 21) / n);
        for (std::size_t i = 0; i < P; ++i) pool.push_back(g(n, 1000 + i));
    }
    void add(const std::string& name, SortFn<K> f) { algs.push_back({name, std::move(f), false, {}}); }
    void add_atlas(const std::string& name, const atlas::Options& o) {
        Alg a{name, [o](std::vector<K>& v) {
                  atlas::sort_tuned(v.data(), v.size(), o); },
              true, {}};
        auto c = pool[0];
        atlas::sort_tuned(c.data(), c.size(), o, &a.st);
        algs.push_back(std::move(a));
    }

    double one_rep(const SortFn<K>& f, std::vector<K>& w) const {
        if (n >= 1000000) {
            std::copy(pool[0].begin(), pool[0].end(), w.begin());
            auto t0 = clk::now();
            f(w);
            return ms_between(t0, clk::now());
        }
        const std::size_t P = pool.size();
        const std::size_t iters = std::max<std::size_t>(P, 8000000 / (n + 16));
        auto t0 = clk::now();
        for (std::size_t i = 0; i < iters; ++i) {
            const auto& s = pool[i % P];
            std::copy(s.begin(), s.end(), w.begin());
            f(w);
        }
        auto t1 = clk::now();
        for (std::size_t i = 0; i < iters; ++i) {
            const auto& s = pool[i % P];
            std::copy(s.begin(), s.end(), w.begin());
            g_sink = g_sink + u64(w[0]) + u64(w[n - 1]);
        }
        auto t2 = clk::now();
        return (ms_between(t0, t1) - ms_between(t1, t2)) / double(iters);
    }

    void run() {
        std::vector<K> w(n);
        for (auto& a : algs) {
            std::copy(pool[0].begin(), pool[0].end(), w.begin());
            a.f(w);
            if (!std::is_sorted(w.begin(), w.end())) {
                std::fprintf(stderr, "ERROR: %s did not sort %s (n=%zu)\n", a.name.c_str(), dist.c_str(), n);
                std::exit(1);
            }
        }
        const int reps = n >= 10000000 ? 9 : (n >= 1000000 ? 15 : 9);
        std::vector<std::vector<double>> t(algs.size());
        for (int r = 0; r < reps; ++r)
            for (std::size_t i = 0; i < algs.size(); ++i) t[i].push_back(one_rep(algs[i].f, w));
        for (std::size_t i = 0; i < algs.size(); ++i)
            g_results.push_back({dist, algs[i].name, n, unsigned(sizeof(K) * 8), median(t[i]),
                                 algs[i].has_stats, algs[i].st});
    }
};

template <class K, class F>
static void run_case(const std::string& dist, GenFn<K> g, std::size_t n, F&& setup) {
    std::fprintf(stderr, "  running %-15s n = %zu ...\r", dist.c_str(), n);
    Case<K> c(dist, g, n);
    setup(c);
    c.run();
    std::fprintf(stderr, "%60s\r", "");
}

template <class F>
static void all_inputs(std::size_t n, F&& setup) {
    run_case<u32>("uniform32", gen::uniform32, n, setup);
    run_case<u32>("ipv4", gen::ipv4, n, setup);
    run_case<u32>("user_ids", gen::user_ids, n, setup);
    run_case<u64>("timestamps_day", gen::timestamps_day, n, setup);
    run_case<u64>("uniform64", gen::uniform64, n, setup);
}

static const std::vector<std::string> kInputs = {"uniform32", "ipv4", "user_ids", "timestamps_day", "uniform64"};

// =====================================================================
//  Output helpers
// =====================================================================
static Result get(const std::string& dist, const std::string& alg, std::size_t n) {
    for (const auto& r : g_results)
        if (r.dist == dist && r.alg == alg && r.n == n) return r;
    std::fprintf(stderr, "missing result %s %s %zu\n", dist.c_str(), alg.c_str(), n);
    std::exit(1);
}

static std::string fmt_ms(double ms) {
    char b[32];
    if (ms < 1) std::snprintf(b, sizeof b, "%.4f", ms);
    else if (ms < 100) std::snprintf(b, sizeof b, "%.2f", ms);
    else std::snprintf(b, sizeof b, "%.1f", ms);
    return b;
}

static std::string fmt_n(std::size_t n) {  // 10000000 -> 10,000,000
    std::string s = std::to_string(n), out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i && (s.size() - i) % 3 == 0) out += ',';
        out += s[i];
    }
    return out;
}

static void rule(int width) { std::printf("%s\n", std::string(width, '-').c_str()); }

static void title(const std::string& t, int width) {
    std::printf("\n");
    rule(width);
    std::printf(" %s\n", t.c_str());
    rule(width);
}

static void write_csv(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); return; }
    std::fprintf(f, "input,algorithm,n,key_bits,ms,Mkeys_per_s,R,b,passes_planned,passes_run\n");
    for (const auto& r : g_results) {
        std::fprintf(f, "%s,%s,%zu,%u,%.6f,%.2f", r.dist.c_str(), r.alg.c_str(), r.n, r.width, r.ms,
                     r.n / (r.ms * 1e3));
        if (r.has_stats)
            std::fprintf(f, ",%u,%u,%u,%u\n", r.st.range_bits, r.st.digit_bits, r.st.passes_planned, r.st.passes_run);
        else
            std::fprintf(f, ",,,,\n");
    }
    std::fclose(f);
    std::printf("\nAll numbers saved to %s\n", path.c_str());
}

// =====================================================================
//  Modes
// =====================================================================
static void mode_main(const std::vector<std::size_t>& sizes) {
    const char* A[] = {"std::sort", "std::stable_sort", "LSD radix", "ATLAS"};
    auto setup = [](auto& c) {
        using K = typename std::decay_t<decltype(c.pool[0])>::value_type;
        c.add("std::sort", [](std::vector<K>& v) { std::sort(v.begin(), v.end()); });
        c.add("std::stable_sort", [](std::vector<K>& v) { std::stable_sort(v.begin(), v.end()); });
        c.add("LSD radix", [](std::vector<K>& v) { lsd_radix_sort(v.data(), v.size()); });
        c.add_atlas("ATLAS", atlas::Options{});
    };
    const int W = 112;
    std::printf("Running time in ms (median). Speedup = other time / ATLAS time; above 1 means ATLAS is faster.\n");
    std::printf("R = bits ATLAS sorts, b = digit width, passes = run/planned (LSD radix always does key_bits/8 passes).\n");

    for (std::size_t n : sizes) {
        all_inputs(n, setup);
        title("n = " + fmt_n(n), W);
        std::printf("%-15s %4s | %10s %12s %10s %10s | %8s %8s | %3s %3s %7s\n", "Input", "Bits",
                    "std::sort", "stable_sort", "LSD radix", "ATLAS", "vs LSD", "vs sort", "R", "b", "passes");
        rule(W);
        for (const auto& d : kInputs) {
            const Result s = get(d, A[0], n);
            const Result st = get(d, A[1], n);
            const Result l = get(d, A[2], n);
            const Result a = get(d, A[3], n);
            std::printf("%-15s %4u | %10s %12s %10s %10s | %7.2fx %7.2fx | %3u %3u %4u/%-2u\n", d.c_str(),
                        a.width, fmt_ms(s.ms).c_str(), fmt_ms(st.ms).c_str(), fmt_ms(l.ms).c_str(),
                        fmt_ms(a.ms).c_str(), l.ms / a.ms, s.ms / a.ms, a.st.range_bits, a.st.digit_bits,
                        a.st.passes_run, a.st.passes_planned);
        }
        rule(W);
        std::fflush(stdout);
    }

    // Summary tables across all sizes.
    auto summary = [&](const std::string& t, auto value, const char* f) {
        const int SW = 18 + 12 * int(sizes.size());
        title(t, SW);
        std::printf("%-16s", "Input");
        for (std::size_t n : sizes) std::printf("%12s", fmt_n(n).c_str());
        std::printf("\n");
        rule(SW);
        for (const auto& d : kInputs) {
            std::printf("%-16s", d.c_str());
            for (std::size_t n : sizes) std::printf(f, value(d, n));
            std::printf("\n");
        }
        rule(SW);
    };
    summary("SUMMARY: ATLAS speedup over LSD radix sort",
            [](const std::string& d, std::size_t n) { return get(d, "LSD radix", n).ms / get(d, "ATLAS", n).ms; },
            "%11.2fx");
    summary("SUMMARY: ATLAS speedup over std::sort",
            [](const std::string& d, std::size_t n) { return get(d, "std::sort", n).ms / get(d, "ATLAS", n).ms; },
            "%11.2fx");
    summary("SUMMARY: ATLAS throughput (million keys per second)",
            [](const std::string& d, std::size_t n) { return n / (get(d, "ATLAS", n).ms * 1e3); }, "%12.1f");
}

static void mode_ablation() {
    const std::vector<std::pair<std::string, std::string>> V = {
        {"LSD radix", "LSD radix (Strategy 1)"},
        {"A0", "+ one-scan histograms"},
        {"A1", "+ digit width from n"},
        {"A2", "+ skip trivial passes"},
        {"A3", "+ range reduction"},
        {"A4", "+ presorted check = ATLAS"}};
    auto setup = [](auto& c) {
        using K = typename std::decay_t<decltype(c.pool[0])>::value_type;
        atlas::Options a0; a0.bmax = 8; a0.range_reduce = false; a0.skip_trivial = false; a0.early_exit = false;
        atlas::Options a1 = a0; a1.bmax = 0;
        atlas::Options a2 = a1; a2.skip_trivial = true;
        atlas::Options a3 = a2; a3.range_reduce = true;
        atlas::Options a4 = a3; a4.early_exit = true;
        c.add("LSD radix", [](std::vector<K>& v) { lsd_radix_sort(v.data(), v.size()); });
        c.add_atlas("A0", a0); c.add_atlas("A1", a1); c.add_atlas("A2", a2);
        c.add_atlas("A3", a3); c.add_atlas("A4", a4);
    };
    const int W = 28 + 16 * 5;
    std::printf("Running time in ms (median) as each ATLAS idea is added, top to bottom.\n");
    for (std::size_t n : {std::size_t(1000000), std::size_t(10000000)}) {
        all_inputs(n, setup);
        title("Ablation, n = " + fmt_n(n), W);
        std::printf("%-28s", "Variant");
        for (const auto& d : kInputs) std::printf("%16s", d.c_str());
        std::printf("\n");
        rule(W);
        for (const auto& v : V) {
            std::printf("%-28s", v.second.c_str());
            for (const auto& d : kInputs) std::printf("%16s", fmt_ms(get(d, v.first, n).ms).c_str());
            std::printf("\n");
        }
        rule(W);
        std::printf("%-28s", "Total speedup over LSD");
        for (const auto& d : kInputs)
            std::printf("%15.2fx", get(d, "LSD radix", n).ms / get(d, "A4", n).ms);
        std::printf("\n");
        rule(W);
        std::fflush(stdout);
    }
}

static void mode_tune(const std::vector<std::size_t>& sizes) {
    const unsigned B[] = {6, 8, 10, 11, 12, 13, 14, 16};
    auto setup = [&](auto& c) {
        for (unsigned b : B) { atlas::Options o; o.bmax = b; c.add_atlas("bmax=" + std::to_string(b), o); }
    };
    std::printf("Time relative to the fastest digit width for that input (1.00 = fastest).\n");
    std::printf("In brackets: passes ATLAS plans with that maximum width. * = what ATLAS picks by default.\n");
    const int W = 12 + 2 * 18;
    for (std::size_t n : sizes) {
        run_case<u32>("uniform32", gen::uniform32, n, setup);
        run_case<u64>("uniform64", gen::uniform64, n, setup);
        title("Digit-width sweep, n = " + fmt_n(n), W);
        std::printf("%-12s%18s%18s\n", "max width", "uniform32", "uniform64");
        rule(W);
        double best32 = 1e300, best64 = 1e300;
        for (unsigned b : B) {
            best32 = std::min(best32, get("uniform32", "bmax=" + std::to_string(b), n).ms);
            best64 = std::min(best64, get("uniform64", "bmax=" + std::to_string(b), n).ms);
        }
        for (unsigned b : B) {
            const Result r32 = get("uniform32", "bmax=" + std::to_string(b), n);
            const Result r64 = get("uniform64", "bmax=" + std::to_string(b), n);
            const char* mark = (b == atlas::max_digit_bits(n)) ? " *" : "  ";
            std::printf("%-12s%11.2f (p=%u)%11.2f (p=%u)\n", (std::to_string(b) + " bits" + mark).c_str(),
                        r32.ms / best32, r32.st.passes_planned, r64.ms / best64, r64.st.passes_planned);
        }
        rule(W);
        std::fflush(stdout);
    }
}

static void mode_small() {
    const std::size_t S[] = {8, 16, 32, 48, 64, 96, 128, 192, 256, 512, 1024};
    auto setup = [](auto& c) {
        using K = typename std::decay_t<decltype(c.pool[0])>::value_type;
        c.add("insertion", [](std::vector<K>& v) { atlas::insertion_sort(v.data(), v.size()); });
        atlas::Options rad; rad.small_path = false;
        c.add_atlas("radix path", rad);
        c.add("std::sort", [](std::vector<K>& v) { std::sort(v.begin(), v.end()); });
    };
    for (std::size_t n : S) {
        run_case<u32>("uniform32", gen::uniform32, n, setup);
        run_case<u64>("uniform64", gen::uniform64, n, setup);
    }
    for (const char* d : {"uniform32", "uniform64"}) {
        const int W = 8 + 3 * 14 + 12;
        title(std::string("Small inputs, ") + d + ": time per sort in microseconds", W);
        std::printf("%-8s%14s%14s%14s%12s\n", "n", "insertion", "radix path", "std::sort", "faster");
        rule(W);
        for (std::size_t n : S) {
            double ins = get(d, "insertion", n).ms * 1e3, rad = get(d, "radix path", n).ms * 1e3,
                   srt = get(d, "std::sort", n).ms * 1e3;
            std::printf("%-8zu%14.3f%14.3f%14.3f%12s\n", n, ins, rad, srt, ins <= rad ? "insertion" : "radix");
        }
        rule(W);
    }
    std::printf("ATLAS uses insertion sort for n <= %zu (32-bit) and n <= %zu (64-bit).\n",
                atlas::small_threshold(32), atlas::small_threshold(64));
}

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "main";
    const std::vector<std::size_t> full = {1000, 10000, 100000, 1000000, 10000000};
    std::printf("ATLAS benchmark, mode: %s\n", mode.c_str());
    if (mode == "main") {
        mode_main(full);
    } else if (mode == "quick") {
        mode_main({1000, 10000, 100000, 1000000});
    } else if (mode == "ablation") {
        mode_ablation();
    } else if (mode == "tune") {
        std::vector<std::size_t> ns = full;
        if (argc > 2) ns = {std::size_t(std::stoull(argv[2]))};
        mode_tune(ns);
    } else if (mode == "small") {
        mode_small();
    } else {
        std::printf("usage: bench [main | quick | ablation | tune [N] | small]\n");
        return 1;
    }
    write_csv("results_" + mode + ".csv");
    return 0;
}
