#!/usr/bin/env python3
"""Composition tests for the synthesized clean comparator and COPY basis."""

from itertools import product

from test_copy_composition import closure


class Market:
    def __init__(self):
        self.lists = []
        self.protected = set()
        self.next_sink = 200_000

    def sink(self):
        x = self.next_sink
        self.next_sink += 1
        self.protected.add(x)
        return x

    def agent(self, pref=None):
        v = len(self.lists)
        self.lists.append(list(pref) if pref is not None else [])
        return v

    def patch(self, owner, target):
        row = self.lists[owner]
        row[row.index(-1)] = target

    def terminate(self, owners):
        for v in owners:
            self.patch(v, self.sink())

    def add_copy(self, wire):
        # Five-agent cell with local owner 4 identified with wire.
        o0, o1, h2, h3 = (self.agent() for _ in range(4))
        self.lists[o0] = [h2, -1, o0]
        self.lists[o1] = [h3, -1, o1]
        self.lists[h2] = [h3, o0, h2]
        self.lists[h3] = [wire, o1, h3]
        self.patch(wire, h2)
        return o0, o1

    def add_comparator(self, p, q):
        # Clean d=4 hit found after 6,082,983 random profiles.
        o, a, h2, h3, h4 = (self.agent() for _ in range(5))
        self.lists[o] = [h4, -1, o]
        self.lists[a] = [h3, -1, a]
        self.lists[h2] = [p, o, h2]
        self.lists[h3] = [q, p, a, h3]
        self.lists[h4] = [h3, h2, q, h4]
        if -1 in self.lists[p]:
            self.patch(p, h3)
        else:
            self.lists[p] = [h3, p]
        if -1 in self.lists[q]:
            self.patch(q, h2)
        else:
            self.lists[q] = [h2, q]
        return o, a


def direct_branch(kind, role, use_copy):
    m = Market()
    x, y = m.agent(), m.agent()
    o1, a1 = m.add_comparator(x, y)
    selected = o1 if kind == "or" else a1
    m.terminate((a1 if kind == "or" else o1,))
    if use_copy:
        pair = m.add_copy(selected)
        selected = pair[0]
        m.terminate((pair[1],))
    z = m.agent()
    if role == "p":
        o2, a2 = m.add_comparator(selected, z)
    else:
        o2, a2 = m.add_comparator(z, selected)
    m.terminate((o2, a2))
    okay = True
    for xb, yb, zb in product((0, 1), repeat=3):
        live = [True] * len(m.lists)
        live[x], live[y], live[z] = not xb, not yb, not zb
        removed = closure(m.lists, live, m.protected)
        s = (xb or yb) if kind == "or" else (xb and yb)
        expected = (int(s or zb), int(s and zb))
        got = (int(o2 in removed), int(a2 in removed))
        if got != expected:
            okay = False
            print("FAIL direct", kind, role, "copy", use_copy,
                  xb, yb, zb, "expected", expected, "got", got,
                  "removed", sorted(removed))
    print("direct", kind, role, "copy", use_copy, "ok", okay,
          "agents", len(m.lists))
    return okay


def fanout_test(kind):
    m = Market()
    x, y = m.agent(), m.agent()
    o1, a1 = m.add_comparator(x, y)
    selected = o1 if kind == "or" else a1
    m.terminate((a1 if kind == "or" else o1,))
    w0, w1 = m.add_copy(selected)
    z0, z1 = m.agent(), m.agent()
    o0, a0 = m.add_comparator(w0, z0)
    o1b, a1b = m.add_comparator(w1, z1)
    m.terminate((o0, a0, o1b, a1b))
    okay = True
    for xb, yb, z0b, z1b in product((0, 1), repeat=4):
        live = [True] * len(m.lists)
        for v, bit in ((x, xb), (y, yb), (z0, z0b), (z1, z1b)):
            live[v] = not bit
        removed = closure(m.lists, live, m.protected)
        s = (xb or yb) if kind == "or" else (xb and yb)
        expected = (int(s or z0b), int(s and z0b),
                    int(s or z1b), int(s and z1b))
        got = tuple(int(v in removed) for v in (o0, a0, o1b, a1b))
        if got != expected:
            okay = False
            print("FAIL fanout", kind, xb, yb, z0b, z1b,
                  "expected", expected, "got", got,
                  "removed", sorted(removed))
    print("fanout", kind, "ok", okay, "agents", len(m.lists))
    return okay


def main():
    okay = True
    for kind in ("or", "and"):
        for role in ("p", "q"):
            for use_copy in (False, True):
                okay &= direct_branch(kind, role, use_copy)
        okay &= fanout_test(kind)
    raise SystemExit(0 if okay else 2)


if __name__ == "__main__":
    main()
