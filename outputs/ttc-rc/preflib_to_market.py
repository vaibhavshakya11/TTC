#!/usr/bin/env python3
"""Build transparent endowed-market blocks from strict PrefLib elections.

Each election with a alternatives becomes an a-agent housing market.  Agent i
owns alternative i; its submitted order is sampled deterministically from the
election's empirical weighted distribution and truncated immediately after i.
Replications scale the trace without adding cross-block preferences.
"""

import argparse
import hashlib
import json
import zipfile
from pathlib import Path


def parse_soc(text: str):
    alternatives = None
    orders = []
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("# NUMBER ALTERNATIVES:"):
            alternatives = int(line.split(":", 1)[1])
        elif line and not line.startswith("#"):
            count_text, order_text = line.split(":", 1)
            order = [int(value) - 1 for value in order_text.split(",")]
            orders.append((int(count_text), order))
    if alternatives is None or not orders:
        raise ValueError("invalid or empty SOC file")
    if any(len(order) != alternatives for _, order in orders):
        raise ValueError("expected complete strict orders")
    return alternatives, orders


def empirical_order(orders, key: str):
    total = sum(count for count, _ in orders)
    digest = hashlib.blake2b(key.encode(), digest_size=8).digest()
    ticket = int.from_bytes(digest, "little") % total
    for count, order in orders:
        if ticket < count:
            return order
        ticket -= count
    raise AssertionError("weighted sample fell through")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--replications", type=int, default=150)
    args = parser.parse_args()
    if args.replications <= 0:
        raise SystemExit("replications must be positive")

    with zipfile.ZipFile(args.archive) as archive:
        files = sorted(name for name in archive.namelist() if name.endswith(".soc"))
        elections = [
            (name, *parse_soc(archive.read(name).decode("utf-8-sig")))
            for name in files
        ]

    n = args.replications * sum(alternatives for _, alternatives, _ in elections)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    lengths = []
    offset = 0
    with args.output.open("w", encoding="utf-8") as output:
        output.write(f"{n}\n")
        for replication in range(args.replications):
            for name, alternatives, orders in elections:
                for owner in range(alternatives):
                    order = empirical_order(orders, f"{name}:{replication}:{owner}")
                    relevant = order[: order.index(owner) + 1]
                    houses = [offset + house for house in relevant]
                    lengths.append(len(houses))
                    output.write(f"{len(houses)} {' '.join(map(str, houses))}\n")
                offset += alternatives

    metadata = {
        "source": "PrefLib dataset 00004 (induced Netflix Prize orders)",
        "construction": "independent endowed blocks; empirical weighted order per agent; truncate after own house",
        "files": len(elections),
        "replications": args.replications,
        "agents": n,
        "relevant_entries": sum(lengths),
        "max_d": max(lengths),
        "mean_d": sum(lengths) / len(lengths),
        "sha256": hashlib.sha256(args.output.read_bytes()).hexdigest(),
    }
    metadata_path = args.output.with_suffix(args.output.suffix + ".json")
    metadata_path.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(metadata, sort_keys=True))


if __name__ == "__main__":
    main()
