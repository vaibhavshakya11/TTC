# TTC root-quotient prototype

This C++20 artifact implements and tests the change-driven root-quotient
algorithm for strict Top Trading Cycles (TTC) with truncated relevant lists.
It contains five exact solvers:

1. simultaneous-round rebuilding, exposing the `sum_t |S_t|` baseline;
2. an independent one-cycle-at-a-time correctness oracle;
3. the known `O(m)` sequential stack/path algorithm;
4. the static `d <= 2` algorithm;
5. the new root-quotient algorithm backed by a rooted link-cut tree.

It also contains a practical threaded parent-pointer version of the same
root-quotient algorithm. That version parallelizes independent root and path
queries, but it is deliberately **not** the claimed work-efficient parallel
implementation: an explicit parent walk can be linear in the height of a tree.
The CSV records those ancestor steps so this limitation cannot be hidden.

The root-quotient implementation maintains only a forest between TTC rounds.
The agents whose choices disappeared are its roots. Each such root chooses a
new house, and contracting each forest component produces a functional graph
on the roots. Its cycles expand through disjoint forest paths to exactly the
next TTC cycles. The total number of quotient vertices is at most `m`, even
when rebuilding performs `Theta(n^2)` live-vertex scans.

## Build and run

```sh
c++ -O3 -std=c++20 ttc_bench.cpp -o ttc_bench
./ttc_bench --test-only
./ttc_bench --csv benchmark.csv
./ttc_bench --scaling-csv scaling.csv
./ttc_bench --ensemble-csv ensemble.csv
```

Sanitizer build:

```sh
c++ -O1 -g -std=c++20 -fsanitize=address,undefined ttc_bench.cpp -o ttc_san
./ttc_san --test-only
```

## Validation coverage

The built-in suite performs 15,777 differential tests:

- 5,450 randomized markets with `2 <= n <= 24` and `1 <= d <= 5`;
- 198 chain/cascade adversarial cases through `n=100`;
- all 10,129 markets with `d <= 3` and `n <= 4`.

Every applicable solver agrees on the final allocation. The current build also
passes AddressSanitizer and UndefinedBehaviorSanitizer.

## Output files

- `benchmark.csv`: single large run for every diagnostic family;
- `scaling.csv`: 1/2/4/8/10-worker measurements on the 10-hardware-thread host;
- `ensemble.csv`: 20 seeds for uniform `d=3`, hub `d=3`, and uniform `d=8`
  markets at `n=100,000`.

The theoretical algorithm and proofs are in `../ttc_algorithm_proof.md`.
