# Publishable TTC code

This bundle contains the canonical, readable source code that directly supports the paper's algorithmic, experimental, and complexity claims. It excludes exploratory gadget searches, failed proof directions, superseded crossover programs, generated results, and compiled binaries.

## Included code

| Path | Purpose |
|---|---|
| `outputs/ttc-prototype/ttc_bench.cpp` | Exact TTC baselines and the persistent root-quotient implementation; its built-in suite contains 15,777 differential tests. |
| `outputs/ttc-rc/ttc_rc_bench.cpp` | Exact batch-parallel rake-compress implementation; its built-in suite contains 16,282 tests. |
| `outputs/ttc-rc/build.sh` | Optimized C++20 build for the RC implementation. |
| `outputs/ttc-rc/run_benchmarks.sh` | Repeated 1/2/4/8-worker benchmark driver. |
| `outputs/ttc-rc/preflib_to_market.py` | Reproducible PrefLib-to-endowed-market converter. |
| `outputs/ttc-rc/summarize.py` | Median and speedup aggregation for raw benchmark rows. |
| `outputs/ttc-d3/ttc_pcomplete_verify.py` | End-to-end circuit-reduction and `d<=3` validation. |
| `outputs/ttc-d3/ttc_choice_split_verify.cpp` | Exhaustive/random verifier for the choice-chain compiler and ORD reduction. |
| `outputs/ttc-d3/round_complexity_verify.cpp` | Verifier for the linear-round `d=2` and adaptive `d=3` constructions. |
| `outputs/ttc-d3/test_clean_basis.py` | Composition checks for the clean AND/OR and COPY basis. |
| `outputs/ttc-d3/test_copy_composition.py` | Four-case COPY truth-table check. |
| `outputs/crossover/crossover3_v2.c` | Corrected pointer-chase crossover microbenchmark with an anti-elision guard. |
| `external/rctree-queries/` | Curated RC-tree/Parlay dependency required by the parallel backend, based on upstream commit `791ad30` with two documented integration patches. |

## Build and validate

```sh
c++ -O3 -std=c++20 outputs/ttc-prototype/ttc_bench.cpp -o outputs/ttc-prototype/ttc_bench
outputs/ttc-prototype/ttc_bench --test-only

outputs/ttc-rc/build.sh
PARLAY_NUM_THREADS=8 outputs/ttc-rc/ttc_rc_bench --test-only

c++ -O3 -std=c++20 outputs/ttc-d3/round_complexity_verify.cpp -o outputs/ttc-d3/round_complexity_verify
outputs/ttc-d3/round_complexity_verify 100

python3 outputs/ttc-d3/ttc_pcomplete_verify.py --trials 10000 --gates 30
```

The root-quotient implementation produced structural speedups of 543.3x, 170.6x, and 18.3x over round rebuilding in the reported principal experiments. The RC implementation reached 2.04x eight-worker self-speedup on the available host but did not beat the optimized sequential baselines. The crossover microbenchmark is a cost-model check, not a production RC-tree timing.

The bundled third-party dependency retains its original license and records its upstream revision and local integration patches in `external/rctree-queries/UPSTREAM.md`. No generated market data is included; the converter documents how to reproduce the disclosed semi-synthetic trace from the source archive.
