# SPDX-License-Identifier: GPL-2.0-or-later
"""Detached E05 policy reference. No Blender geometry, GPU or physical byte budget."""
from collections import deque
from random import Random


def plan(requested, edges, full, exact, triangle_budget):
    """Return coherent (levels, edge masks, triangles), or None without publication.

    Edges: (region_a, side_a, region_b, side_b). Only manifold paired full
    lattice edges are admitted. Caller establishes correspondence and orientation.
    Exact regions force full resolution. Only promotion, never downsampling below
    the requested display level. Input list covers the complete required frame.
    """
    n = len(requested)
    if not 0 <= full <= 12 or triangle_budget < 0:
        return None
    if any(not 0 <= l <= full for l in requested) or any(not 0 <= i < n for i in exact):
        return None
    adj = [[None] * 4 for _ in range(n)]
    for a, sa, b, sb in edges:
        if not (0 <= a < n and 0 <= b < n and a != b and 0 <= sa < 4 and 0 <= sb < 4):
            return None
        if adj[a][sa] is not None or adj[b][sb] is not None:
            return None
        adj[a][sa], adj[b][sb] = b, a
    levels = list(requested)
    for i in exact:
        levels[i] = full
    queue = deque(range(n))
    queued = [True] * n
    while queue:
        a = queue.popleft()
        queued[a] = False
        for b in adj[a]:
            if b is not None and levels[b] < levels[a] - 1:
                levels[b] = levels[a] - 1
                if not queued[b]:
                    queue.append(b)
                    queued[b] = True
    masks, total = [], 0
    for a, level in enumerate(levels):
        mask = sum(1 << side for side, b in enumerate(adj[a]) if b is not None and levels[b] == level + 1)
        masks.append(mask)
        cells = 1 << level
        marked = mask.bit_count()
        affected = int(bool(mask)) if cells == 1 else cells * marked - sum(
            bool(mask & (1 << s) and mask & (1 << ((s + 1) % 4))) for s in range(4))
        total += 2 * cells * cells + 2 * affected + cells * marked
        if total > triangle_budget:
            return None
    return levels, masks, total


def grid(w, h):
    return [(y*w+x, 1, y*w+x+1, 3) for y in range(h) for x in range(w-1)] + [
        (y*w+x, 2, (y+1)*w+x, 0) for y in range(h-1) for x in range(w)]


def oracle(requested, edges, full, exact):
    # Independent exhaustive all-source shortest-distance envelope.
    n = len(requested)
    adj = [[] for _ in range(n)]
    for a, _, b, _ in edges:
        adj[a].append(b)
        adj[b].append(a)
    base = [full if i in exact else l for i, l in enumerate(requested)]
    expected = base.copy()
    for src, l in enumerate(base):
        seen = {src}
        q = deque([(src, l)])
        while q:
            a, level = q.popleft()
            expected[a] = max(expected[a], level)
            if level > 1:
                for b in adj[a]:
                    if b not in seen:
                        seen.add(b)
                        q.append((b, level - 1))
    return expected


def main():
    rng = Random(20261213)
    for _ in range(300):
        w, h = rng.randint(1, 9), rng.randint(1, 9)
        edges = grid(w, h)
        rng.shuffle(edges)
        requested = [rng.randrange(7) for _ in range(w*h)]
        exact = set(rng.sample(range(w*h), rng.randrange(min(w*h, 5)+1)))
        old = requested.copy()
        levels, masks, total = plan(requested, edges, 6, exact, 10**9)
        assert levels == oracle(requested, edges, 6, exact)
        assert all(levels[i] == 6 for i in exact)
        assert requested == old
        for a, sa, b, sb in edges:
            assert abs(levels[a]-levels[b]) <= 1
            assert bool(masks[a] & (1 << sa)) == (levels[a] < levels[b])
            assert bool(masks[b] & (1 << sb)) == (levels[b] < levels[a])
        assert plan(requested, edges, 6, exact, total) == (levels, masks, total)
        assert plan(requested, edges, 6, exact, total-1) is None
    assert plan([0, 0], [(0, 0, 1, 0)]*2, 6, set(), 10**9) is None
    assert plan([0], [(0, 0, 0, 1)], 6, set(), 10**9) is None
    w = h = 32
    requested = [4 if (x-15.5)**2+(y-15.5)**2 < 64 else 1 for y in range(h) for x in range(w)]
    exact = {y*w+x for y in range(h) for x in range(w) if (x-15.5)**2+(y-15.5)**2 < 16}
    levels, masks, total = plan(requested, grid(w,h), 6, exact, 10**9)
    dense = w*h*2*(1 << 6)**2
    print(f'PASS: 300 oracle cases; synthetic grid triangles {total}/{dense}; reduction {100*(1-total/dense):.3f}%')


if __name__ == '__main__':
    main()
