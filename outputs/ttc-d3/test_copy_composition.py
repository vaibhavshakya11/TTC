#!/usr/bin/env python3
"""Compose the isolated TTC comparator with the synthesized COPY normalizer."""


def closure(lists, live, protected):
    n = len(lists)
    removed = set()
    while True:
        succ = {}
        for v in range(n):
            if not live[v]:
                continue
            succ[v] = next(h for h in lists[v]
                           if h in protected or (h < n and live[h]))
        cycles = set()
        done = set()
        for start in range(n):
            if not live[start] or start in done:
                continue
            path, pos = [], {}
            v = start
            while v < n and live[v] and v not in done and v not in pos:
                pos[v] = len(path)
                path.append(v)
                v = succ[v]
            if v < n and live[v] and v in pos:
                cycles.update(path[pos[v]:])
            done.update(path)
        if not cycles:
            return removed
        for v in cycles:
            live[v] = False
        removed.update(cycles)


def add_copy(lists, shared_input, future0, future1):
    """Add four fresh agents; shared_input plays local COPY owner 4."""
    base = len(lists)
    o0, o1, h2, h3 = range(base, base + 4)
    lists.extend([
        [h2, future0, o0],
        [h3, future1, o1],
        [h3, o0, h2],
        [shared_input, o1, h3],
    ])
    return o0, o1, h2


def build():
    # Isolated seven-agent comparator: O,A,H2,H3,H4,P,Q.
    # The two placeholder future targets are patched to the COPY helpers below.
    sink = 10_000
    lists = [
        [4, -1, 0],
        [2, -1, 1],
        [3, 1, 2],
        [5, 6, 3],
        [6, 0, 4],
        [sink, 5],
        [2, 6],
    ]
    # Protected terminal consumers for normalized copies.
    oo0, oo1, ohelper = add_copy(lists, 0, sink + 1, sink + 2)
    aa0, aa1, ahelper = add_copy(lists, 1, sink + 3, sink + 4)
    lists[0][1] = ohelper
    lists[1][1] = ahelper
    return lists, {sink, sink + 1, sink + 2, sink + 3, sink + 4}, (oo0, oo1), (aa0, aa1)


def main():
    lists, protected, ocopies, acopies = build()
    okay = True
    for bits in range(4):
        live = [True] * len(lists)
        live[5] = not bool(bits & 1)
        live[6] = not bool(bits & 2)
        removed = closure(lists, live, protected)
        got_o = tuple(int(v in removed) for v in ocopies)
        got_a = tuple(int(v in removed) for v in acopies)
        exp_o = int(bits != 0)
        exp_a = int(bits == 3)
        row_ok = got_o == (exp_o, exp_o) and got_a == (exp_a, exp_a)
        okay &= row_ok
        print(bits & 1, (bits >> 1) & 1, "ORcopies", got_o,
              "ANDcopies", got_a, "ok", row_ok, "removed", sorted(removed))
    raise SystemExit(0 if okay else 2)


if __name__ == "__main__":
    main()
