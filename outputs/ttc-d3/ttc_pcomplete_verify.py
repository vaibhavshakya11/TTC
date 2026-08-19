#!/usr/bin/env python3
"""End-to-end validator for the proposed P-hardness reduction.

The reducer maps a fan-in-two monotone circuit of gate fan-out at most two to
an unrestricted TTC market made from the clean comparator and COPY cells.  It
then applies the choice-chain compiler and verifies ordinary simultaneous TTC
on the resulting d=3 market.
"""

import argparse
import random
from itertools import product


def ttc(lists):
    n = len(lists)
    live = [True] * n
    allocation = [-1] * n
    while any(live):
        succ = [-1] * n
        for v in range(n):
            if live[v]:
                succ[v] = next(h for h in lists[v] if live[h])
        cycles = set()
        done = set()
        for start in range(n):
            if not live[start] or start in done:
                continue
            path, pos = [], {}
            v = start
            while live[v] and v not in done and v not in pos:
                pos[v] = len(path)
                path.append(v)
                v = succ[v]
            if live[v] and v in pos:
                cycles.update(path[pos[v]:])
            done.update(path)
        assert cycles
        for v in cycles:
            allocation[v] = succ[v]
        for v in cycles:
            live[v] = False
    return allocation


class Market:
    def __init__(self):
        self.lists = []
        self.sink_owner = self.agent()
        self.lists[self.sink_owner] = [self.sink_owner]

    def agent(self, pref=None):
        v = len(self.lists)
        self.lists.append(list(pref) if pref is not None else [])
        return v

    def patch(self, owner, target):
        row = self.lists[owner]
        assert row.count(-1) == 1, (owner, row)
        row[row.index(-1)] = target

    def terminate(self, owner):
        self.patch(owner, self.sink_owner)

    def source_occurrence(self, bit):
        v = self.agent()
        self.lists[v] = [v] if bit else [-1, v]
        return v

    def add_copy(self, wire):
        o0, o1, h2, h3 = (self.agent() for _ in range(4))
        self.lists[o0] = [h2, -1, o0]
        self.lists[o1] = [h3, -1, o1]
        self.lists[h2] = [h3, o0, h2]
        self.lists[h3] = [wire, o1, h3]
        self.patch(wire, h2)
        return o0, o1

    def add_comparator(self, p, q):
        o, a, h2, h3, h4 = (self.agent() for _ in range(5))
        self.lists[o] = [h4, -1, o]
        self.lists[a] = [h3, -1, a]
        self.lists[h2] = [p, o, h2]
        self.lists[h3] = [q, p, a, h3]
        self.lists[h4] = [h3, h2, q, h4]
        if -1 in self.lists[p]:
            self.patch(p, h3)
        if -1 in self.lists[q]:
            self.patch(q, h2)
        return o, a


def evaluate_circuit(nodes):
    value = []
    for node in nodes:
        if node[0] == "input":
            value.append(bool(node[1]))
        elif node[0] == "and":
            value.append(value[node[1]] and value[node[2]])
        elif node[0] == "or":
            value.append(value[node[1]] or value[node[2]])
        else:
            raise ValueError(node)
    return value


def reduce_circuit(nodes, output):
    values = evaluate_circuit(nodes)
    outgoing = [[] for _ in nodes]
    for gate, node in enumerate(nodes):
        if node[0] in ("and", "or"):
            outgoing[node[1]].append((gate, 0))
            outgoing[node[2]].append((gate, 1))
    assert all(len(edges) <= 2 or nodes[v][0] == "input"
               for v, edges in enumerate(outgoing))

    market = Market()
    edge_port = {}
    gate_selected = {}
    for v, node in enumerate(nodes):
        if node[0] == "input":
            for edge in outgoing[v]:
                edge_port[edge] = market.source_occurrence(values[v])
            continue

        p = edge_port[(v, 0)]
        q = edge_port[(v, 1)]
        or_wire, and_wire = market.add_comparator(p, q)
        selected = and_wire if node[0] == "and" else or_wire
        discarded = or_wire if node[0] == "and" else and_wire
        market.terminate(discarded)
        gate_selected[v] = selected

        fanout = len(outgoing[v])
        if fanout == 0:
            market.terminate(selected)
        elif fanout == 1:
            edge_port[outgoing[v][0]] = selected
        else:
            copy0, copy1 = market.add_copy(selected)
            edge_port[outgoing[v][0]] = copy0
            edge_port[outgoing[v][1]] = copy1

    query = gate_selected[output]
    assert -1 not in sum(market.lists, [])
    return market.lists, query, values[output]


def split_to_d3(lists, query):
    n = len(lists)
    block_start = []
    block_size = []
    total = 0
    for v, row in enumerate(lists):
        assert row[-1] == v and len(set(row)) == len(row)
        alternatives = len(row) - 1
        size = max(1, alternatives - 1)
        block_start.append(total)
        block_size.append(size)
        total += size
    public = [block_start[v] + block_size[v] - 1 for v in range(n)]
    out = [[] for _ in range(total)]
    for v, row in enumerate(lists):
        alts = row[:-1]
        start = block_start[v]
        if len(alts) <= 2:
            owner = public[v]
            out[owner] = [public[u] for u in alts] + [owner]
            continue
        # The generated reduction uses at most three alternatives, but retain
        # the general choice-chain construction for validation.
        x0 = start
        out[x0] = [public[alts[0]], public[alts[1]], x0]
        for j in range(1, len(alts) - 1):
            owner = start + j
            out[owner] = [owner - 1, public[alts[j + 1]], owner]
    assert max(map(len, out)) <= 3
    return out, public[query]


def random_circuit(rng, gates):
    # Start with enough constants.  Gate outputs have capacity two; input
    # constants may be duplicated freely by the logspace reduction.
    inputs = max(2, gates // 4)
    nodes = [("input", rng.randrange(2)) for _ in range(inputs)]
    remaining = [0] * inputs
    for _ in range(gates):
        candidates = [i for i, node in enumerate(nodes)
                      if node[0] == "input" or remaining[i] < 2]
        if not candidates:
            nodes.append(("input", rng.randrange(2)))
            remaining.append(0)
            candidates.append(len(nodes) - 1)
        a = rng.choice(candidates)
        remaining[a] += 1
        candidates = [i for i, node in enumerate(nodes)
                      if node[0] == "input" or remaining[i] < 2]
        b = rng.choice(candidates)
        remaining[b] += 1
        nodes.append((rng.choice(("and", "or")), a, b))
        remaining.append(0)
    return nodes, len(nodes) - 1


def bounded_fanout_shapes(gates, inputs=2):
    """Enumerate fan-in-two monotone DAGs with fan-out at most two."""
    nodes = [("input", 0) for _ in range(inputs)]
    usage = [0] * inputs

    def visit(left):
        if left == 0:
            yield tuple(nodes)
            return
        old_n = len(nodes)
        for a in range(old_n):
            for b in range(a, old_n):
                needed_a = 1 + int(a == b)
                needed_b = 0 if a == b else 1
                if usage[a] + needed_a > 2 or usage[b] + needed_b > 2:
                    continue
                usage[a] += needed_a
                if b != a:
                    usage[b] += needed_b
                for kind in ("and", "or"):
                    nodes.append((kind, a, b))
                    usage.append(0)
                    yield from visit(left - 1)
                    usage.pop()
                    nodes.pop()
                usage[a] -= needed_a
                if b != a:
                    usage[b] -= needed_b

    yield from visit(gates)


def exhaustive_check(max_gates):
    cases = 0
    shapes = 0
    largest = (0, 0)
    for gates in range(1, max_gates + 1):
        for shape in bounded_fanout_shapes(gates):
            shapes += 1
            for bits in product((0, 1), repeat=2):
                nodes = list(shape)
                nodes[0] = ("input", bits[0])
                nodes[1] = ("input", bits[1])
                result = verify_one(nodes, len(nodes) - 1)
                cases += 1
                if not result[0]:
                    print("FAIL exhaustive", gates, bits, result[1:],
                          "nodes", nodes)
                    raise SystemExit(2)
                largest = max(largest, result[1])
    print("PASS exhaustive_shapes", shapes, "input_cases", cases,
          "max_gates", max_gates, "largest_unsplit", largest[0],
          "largest_d3", largest[1])


def verify_one(nodes, output):
    lists, query, bit = reduce_circuit(nodes, output)
    allocation = ttc(lists)
    if (allocation[query] == query) != (not bit):
        return False, "unsplit", lists, query, bit
    split, split_query = split_to_d3(lists, query)
    allocation3 = ttc(split)
    if (allocation3[split_query] == split_query) != (not bit):
        return False, "split", split, split_query, bit
    return True, (len(lists), len(split)), None, None, None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--trials", type=int, default=10_000)
    parser.add_argument("--gates", type=int, default=30)
    parser.add_argument("--exhaustive-gates", type=int, default=0)
    parser.add_argument("--seed", type=int, default=0x50524F4F46)
    args = parser.parse_args()
    if args.exhaustive_gates:
        exhaustive_check(args.exhaustive_gates)
    rng = random.Random(args.seed)
    largest = (0, 0)
    for trial in range(args.trials):
        nodes, output = random_circuit(rng, rng.randint(1, args.gates))
        result = verify_one(nodes, output)
        if not result[0]:
            print("FAIL", trial, result[1:], "nodes", nodes)
            raise SystemExit(2)
        largest = max(largest, result[1])
    print("PASS trials", args.trials, "max_gates", args.gates,
          "largest_unsplit", largest[0], "largest_d3", largest[1],
          "seed", args.seed)


if __name__ == "__main__":
    main()
