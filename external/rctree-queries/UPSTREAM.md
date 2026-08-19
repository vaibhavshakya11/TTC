# RC-tree/Parlay provenance

This directory is a build-minimal subset of [`cmuparlay/rctree-queries`](https://github.com/cmuparlay/rctree-queries) at commit `791ad30b09ecec714fd01aaaf5a1f910cdada93d`.

The original license is retained. Two headers contain application-level integration patches used by the TTC backend:

- `RCtrees/cluster.h` adds independent query-epoch and query-root fields for batched representative queries.
- `RCtrees/incMST.h` adds optional segment retention and reporting to compressed-path-tree construction so TTC can enumerate original path vertices.

All other bundled dependency files are copied from that checkout. The subset was obtained from the compiler's transitive dependency list for `outputs/ttc-rc/ttc_rc_bench.cpp`.
