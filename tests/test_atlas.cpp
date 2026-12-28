// Correctness tests: ATLAS against std::sort and std::stable_sort.
#include <algorithm>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

#include "../src/atlas.h"

static int checks = 0, failures = 0;

static void expect(bool ok, const char* what, std::size_t n, unsigned bits) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL %s (n = %zu, range = %u bits)\n", what, n, bits);
    }
}

// Every combination of the on/off switches and a few forced digit widths.
static std::vector<atlas::Options> all_options() {
    std::vector<atlas::Options> out;
    for (unsigned bmax : {0u, 6u, 11u, 16u})
        for (int m = 0; m < 16; ++m) {
            atlas::Options o;
            o.bmax = bmax;
            o.small_path = m & 1;
            o.early_exit = m & 2;
            o.range_reduce = m & 4;
            o.skip_trivial = m & 8;
            out.push_back(o);
        }
    return out;
}

template <class K>
static void check_keys(const std::vector<K>& input, unsigned bits) {
    static const auto options = all_options();
    auto expected = input;
    std::sort(expected.begin(), expected.end());
    for (const auto& o : options) {
        auto v = input;
        atlas::sort_tuned(v.data(), v.size(), o);
        expect(v == expected, "keys", input.size(), bits);
    }
}

template <class Item, class K>
static void check_stable(const std::vector<K>& keys, unsigned bits) {
    std::vector<Item> v;
    for (std::size_t i = 0; i < keys.size(); ++i) v.push_back({keys[i], static_cast<uint32_t>(i)});
    auto expected = v;
    std::stable_sort(expected.begin(), expected.end(), [](const Item& a, const Item& b) { return a.key < b.key; });
    atlas::sort(v);
    expect(std::equal(v.begin(), v.end(), expected.begin(),
                      [](const Item& a, const Item& b) { return a.key == b.key && a.id == b.id; }),
           "stability", keys.size(), bits);
}

template <class K, class Item>
static void run() {
    const unsigned W = sizeof(K) * 8;
    const K top = std::numeric_limits<K>::max();
    std::mt19937_64 rng(42);
    for (std::size_t n : {0, 1, 2, 47, 48, 49, 65, 1000, 2048, 2049, 5000}) {
        for (unsigned bits = 1; bits <= W; ++bits) {      // keys that span `bits` bits, with an offset
            const K range = top >> (W - bits);
            const K offset = range == top ? 0 : static_cast<K>(rng()) % (top - range);
            std::vector<K> v(n);
            for (auto& x : v) x = offset + (static_cast<K>(rng()) & range);
            check_keys(v, bits);
            check_stable<Item>(v, bits);
        }
        std::vector<K> v(n, top);                          // all keys equal
        check_keys(v, 0);
        for (std::size_t i = 0; i < n; ++i) v[i] = i % 2 ? top : 0;   // extreme values
        check_keys(v, W);
        check_stable<Item>(v, W);
        for (std::size_t i = 0; i < n; ++i) v[i] = static_cast<K>(i);  // sorted, then reversed
        check_keys(v, W);
        std::reverse(v.begin(), v.end());
        check_keys(v, W);
    }
}

int main() {
    run<uint32_t, atlas::Item32>();
    run<uint64_t, atlas::Item64>();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
