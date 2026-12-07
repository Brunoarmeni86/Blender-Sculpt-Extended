"""XP02-N2a: ordered raw-normal accumulation and seam history model.
Quad normals are synthetic inputs, not Blender's normal_quad_v3.
"""
import random
import struct
import unittest


def f32(x):
    return struct.unpack('f', struct.pack('f', x))[0]


def accumulate(quads):
    acc = [0.0, 0.0, 0.0]
    for q in quads:
        for k in range(3):
            acc[k] = f32(acc[k] + q[k])
    scale = f32(1.0 / len(quads))
    return struct.pack('3f', *(f32(a * scale) for a in acc))


def reference(side, quads):
    # Scatter in four separate passes, preserving native accumulation order.
    w = side - 1
    per_vertex = [[] for _ in range(side * side)]
    for dx, dy in ((0, 0), (1, 0), (1, 1), (0, 1)):
        for qy in range(w):
            for qx in range(w):
                per_vertex[(qy + dy) * side + qx + dx].append(quads[qy*w + qx])
    return [accumulate(q) for q in per_vertex]


def candidate(side, x, y, read):
    w = side - 1
    coords = ((x, y), (x-1, y), (x-1, y-1), (x, y-1))
    return accumulate([read(qx, qy) for qx, qy in coords
                       if 0 <= qx < w and 0 <= qy < w])


class Tests(unittest.TestCase):
    def test_order_and_halo(self):
        rng = random.Random(427)
        checked = 0
        for _ in range(120):
            side = rng.randrange(2, 18)
            w = side - 1
            values = [-1.0, -0.0, 0.0, 1.0, f32(1e-8), f32(-1e-8)]
            quads = [tuple(rng.choice(values) for _ in range(3)) for _ in range(w*w)]
            ref = reference(side, quads)
            for y in range(side):
                for x in range(side):
                    touched = []
                    def read(qx, qy):
                        touched.append((qx, qy))
                        return quads[qy*w+qx]
                    self.assertEqual(candidate(side, x, y, read), ref[y*side+x])
                    self.assertTrue(1 <= len(touched) <= 4)
                    self.assertEqual(len(set(touched)), len(touched))
                    checked += 1
        print('checked_vertices=', checked)

    def test_seam_history(self):
        # One scalar component of an ordered two-input seam average.
        avg = lambda a, b: f32(f32(a + b) * 0.5)
        old_a, raw_b, new_a = 0.0, 1.0, -1.0
        old_shared = avg(old_a, raw_b)
        regional = avg(new_a, old_shared)
        full = avg(new_a, raw_b)
        self.assertEqual(regional, -0.25)
        self.assertEqual(full, 0.0)
        self.assertNotEqual(regional, full)

    def test_order_sensitivity(self):
        q = [(1., 0., 0.), (f32(1e-8), 0., 0.), (-1., 0., 0.)]
        self.assertNotEqual(accumulate(q), accumulate([q[0], q[2], q[1]]))


if __name__ == '__main__':
    unittest.main()
