"""Detached integer graph model: admission/rollback only, not Blender math."""
import random


def closure(rows, active, rings):
    seen = set(active)
    front = set(active)
    for _ in range(rings):
        front = {j for i in front for j in rows[i]} - seen
        seen |= front
    return seen


def smooth(values, rows, active, iterations):
    values = dict(values)
    for _ in range(iterations):
        updates = {i: (values[i] + sum(values[j] for j in rows[i])) // (1 + len(rows[i])) for i in active}
        values.update(updates)
    return values


def transaction(master, rows, passes, cap, generation, current):
    # Conservative union for this fixed graph model; native dynamic passes need fresh proof.
    support = set().union(*(closure(rows, active, 1) for active in passes))
    if len(support) > cap or generation != current:
        return None
    staged = {i: master[i] for i in support}
    for active in passes:
        staged = smooth(staged, rows, active, 4)
    return {**master, **staged}


def main():
    rng = random.Random(42)
    cases = rejected = differences = 0
    for _ in range(1000):
        n = rng.randrange(5, 65)
        rows = [sorted({(i-1)%n, (i+1)%n, rng.randrange(n)} - {i}) for i in range(n)]
        master = {i: rng.randrange(-1000, 1001) for i in range(n)}
        original = dict(master)
        passes = [set(rng.sample(range(n), rng.randrange(1, n+1))) for _ in range(rng.randrange(1, 5))]
        expected = dict(master)
        for active in passes:
            expected = smooth(expected, rows, active, 4)
        support = set().union(*(closure(rows, a, 1) for a in passes))
        assert transaction(master, rows, passes, len(support), 1, 1) == expected
        assert master == original
        assert transaction(master, rows, passes, len(support)-1, 1, 1) is None
        assert master == original
        assert transaction(master, rows, passes, len(support), 1, 2) is None
        assert master == original
        rejected += 2
        merged = smooth(master, rows, set().union(*passes), 4)
        differences += merged != expected
        cases += 1
    print(f'{cases} exact staged vs dense sequences; {rejected} rejected transactions; {differences} merged-pass mismatches; all master inputs unchanged')

if __name__ == '__main__':
    main()
