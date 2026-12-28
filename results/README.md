# Saved benchmark output

Each file is the printed output of one benchmark mode, for example `./bench main > main.txt`. All runs used one thread on an Intel Core Ultra 7 265K with 32 GB of memory and Windows 11, compiled with `g++ -std=c++17 -O2`.

| File | What it measures |
|---|---|
| `main.txt` | the four sorts on five inputs, from 1,000 to 10,000,000 keys |
| `quick.txt` | the same, up to 1,000,000 keys |
| `ablation.txt` | LSD radix sort with the ATLAS ideas added one at a time |
| `small.txt` | insertion sort, the radix path and `std::sort` on 8 to 1,024 keys |
| `tune.txt` | different maximum digit widths |

In `tune.txt`, the `*` marks the width given by an earlier rule that looked only at the number of keys. ATLAS now also uses the range: for 10,000 keys or more, the maximum is 10 bits for ranges up to 32 bits. For wider ranges it is 8 bits, or 13 bits from 4,194,304 keys.

Timings vary between runs by up to about 35%, so small differences don't mean much.
