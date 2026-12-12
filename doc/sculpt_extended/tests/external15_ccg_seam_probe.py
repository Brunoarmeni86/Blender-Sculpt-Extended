"""Detached seam model, not Blender/OpenSubdiv. Uses explicit float32 operations.
Demonstrates why a virtual grid must distinguish raw and published seam values.
"""
import struct
import random


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def ordered_mean(values):
    acc = f32(0.0)
    for value in values:
        acc = f32(acc + value)
    return f32(acc * f32(1.0 / len(values)))


def bits(value):
    return struct.pack('<f', value)


def main():
    rng = random.Random(42)
    checks = different = 0
    for n in (2, 3, 4, 5, 8, 16):
        for _ in range(256):
            raw = [f32(rng.uniform(-10, 10)) for _ in range(n)]
            published = ordered_mean(raw)
            changed = rng.randrange(n)
            replacement = f32(rng.uniform(-10, 10))
            new_raw = raw.copy()
            new_raw[changed] = replacement
            full = ordered_mean(new_raw)
            # Hypothetical partial update: refresh one occurrence, use previously
            # averaged values at other occurrences. This is not a native oracle.
            mixed = [published] * n
            mixed[changed] = replacement
            local = ordered_mean(mixed)
            # Reconstruct from immutable raw inputs in original order.
            reconstructed = ordered_mean([replacement if i == changed else raw[i]
                                          for i in range(n)])
            assert bits(full) == bits(reconstructed)
            different += bits(local) != bits(full)
            checks += 1
    print(f'ordered raw replay exact: {checks}/{checks}')
    print(f'mixed raw/published differs from full raw mean: {different}/{checks}')
    print('illustrative scalar group: old raw=(0, 2), new raw=(4, 2)')
    print('old published=', ordered_mean([0,2]), 'mixed=', ordered_mean([4,1]),
          'full=', ordered_mean([4,2]))

if __name__ == '__main__':
    main()
