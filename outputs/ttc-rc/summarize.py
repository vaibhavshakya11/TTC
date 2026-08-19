#!/usr/bin/env python3
import csv
import statistics
import sys
from collections import defaultdict


rows = list(csv.DictReader(open(sys.argv[1], encoding="utf-8")))
groups = defaultdict(list)
for row in rows:
    groups[(row["scenario"], int(row["n"]), int(row["workers"]))].append(row)

single = {}
for (scenario, n, workers), group in groups.items():
    if workers == 1:
        single[(scenario, n)] = statistics.median(
            float(row["rc_e2e_ms"]) for row in group
        )

columns = [
    "scenario", "n", "workers", "rc_e2e_ms", "linear_ms", "pointer_ms",
    "rebuild_ms", "lct_ms", "rc_parallel_speedup", "linear_over_rc",
    "pointer_over_rc", "rebuild_over_rc", "lct_over_rc",
]
writer = csv.writer(sys.stdout)
writer.writerow(columns)
for key in sorted(groups):
    scenario, n, workers = key
    group = groups[key]
    median = lambda name: statistics.median(float(row[name]) for row in group)
    rc = median("rc_e2e_ms")
    values = [
        scenario, n, workers, rc, median("linear_ms"), median("pointer_ms"),
        median("rebuild_ms"), median("lct_ms"), single[(scenario, n)] / rc,
        median("linear_ms") / rc, median("pointer_ms") / rc,
        median("rebuild_ms") / rc, median("lct_ms") / rc,
    ]
    writer.writerow(values)
