"""Detached EXTERNAL04 synthetic compression probe; not a Blender test.
Requires NumPy and an installed libzstd discoverable by ctypes. No runtime BSE dependency.
"""
import ctypes as C
import ctypes.util
import numpy as np

z = C.CDLL(ctypes.util.find_library("zstd"))
z.ZSTD_versionString.restype = C.c_char_p
z.ZSTD_compressBound.argtypes = [C.c_size_t]
z.ZSTD_compressBound.restype = C.c_size_t
z.ZSTD_compress.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t, C.c_int]
z.ZSTD_compress.restype = C.c_size_t
z.ZSTD_decompress.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t]
z.ZSTD_decompress.restype = C.c_size_t
z.ZSTD_isError.argtypes = [C.c_size_t]
z.ZSTD_isError.restype = C.c_uint


def compress(a):
    n = len(a)
    buf = C.create_string_buffer(z.ZSTD_compressBound(n))
    m = z.ZSTD_compress(buf, len(buf), a, n, 1)
    assert not z.ZSTD_isError(m)
    return buf.raw[:m]


def decompress(a, n):
    buf = C.create_string_buffer(n)
    m = z.ZSTD_decompress(buf, n, a, len(a))
    assert not z.ZSTD_isError(m) and m == n
    return buf.raw


def transform(a, mode):
    u = a.reshape(-1, 3).view("<u4").copy()
    if mode == "xor+shuffle":
        u[1:] ^= u[:-1].copy()
    if mode == "raw":
        return u.tobytes()
    return u.view("u1").reshape(-1, 12).T.copy().tobytes()


def inverse(b, mode):
    if mode == "raw":
        return b
    u = np.frombuffer(b, dtype="u1").reshape(12, -1).T.copy().view("<u4").reshape(-1, 3)
    if mode == "xor+shuffle":
        u = np.bitwise_xor.accumulate(u, axis=0)
    return u.tobytes()


def main():
    rng = np.random.default_rng(42)
    print("zstd", z.ZSTD_versionString().decode())
    for side in (65, 129):
        y, x = np.mgrid[0:side, 0:side] / (side - 1)
        a = np.stack([x, y, .03*np.sin(8*x)*np.cos(8*y)], axis=-1).astype("<f4")
        sparse = np.zeros_like(a)
        sel = (x-.5)**2 + (y-.5)**2 < .12**2
        sparse[sel] = a[sel]*.01
        for name, p in [
            ("smooth_coords", a), ("sparse_delta", sparse),
            ("noisy_delta", rng.normal(0, .01, a.shape).astype("<f4")),
            ("all_bits", rng.integers(0, 2**32, a.shape, dtype="<u4").view("<f4"))
        ]:
            raw = p.tobytes()
            sizes = []
            for mode in ("raw", "shuffle", "xor+shuffle"):
                tr = transform(p, mode)
                enc = compress(tr)
                dec = decompress(enc, len(raw))
                assert inverse(dec, mode) == raw
                sizes.append(len(enc))
            print(side, name, len(raw), *sizes, "best_ratio", round(len(raw)/min(sizes), 2))


if __name__ == "__main__":
    main()
