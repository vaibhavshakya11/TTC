# Batch-parallel TTC artifact

`ttc_rc_bench.cpp` implements exact TTC using a batch-dynamic rake-compress
forest, a batch-updated preference segment tree, quotient pointer doubling,
parallel virtual-tree pruning, and output-sensitive RC path expansion.

Build and verify:

```sh
./build.sh
PARLAY_NUM_THREADS=8 ./ttc_rc_bench --test-only
```

Compare with the Abraham-style linear stack, round rebuilding, the dynamic
link-cut prototype, and the Garg-style round/pointer-jumping baseline:

```sh
PARLAY_NUM_THREADS=8 ./ttc_rc_bench --n 100000 --d 3 --family uniform --compare
```

The optional real-preference trace is an explicitly derived benchmark, not an
observed housing exchange. Build it from the official PrefLib Netflix archive:

```sh
python3 preflib_to_market.py ../../data/preflib/00004_netflix.zip \
  ../../data/preflib/netflix-endowed-105k.market --replications 150
PARLAY_NUM_THREADS=8 ./ttc_rc_bench \
  --market-file ../../data/preflib/netflix-endowed-105k.market --compare
```

For a benchmark matrix, set `WORKERS`, `REPETITIONS`, and optionally
`REAL_MARKET`, then run `./run_benchmarks.sh results.csv`.
