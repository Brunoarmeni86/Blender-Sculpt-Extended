"""Dedicated compact-region Warp kernels for Sculpt Smooth A2.

The topology and full position buffer remain resident. Only influenced vertex
indices and weights are uploaded per dab, and only compact results are read
back. Neighbours outside the active set form a read-only continuity collar.
"""

import warp as wp


@wp.kernel
def sculpt_smooth_laplacian(
    positions: wp.array(dtype=wp.vec3),
    offsets: wp.array(dtype=wp.int32),
    neighbors: wp.array(dtype=wp.int32),
    active: wp.array(dtype=wp.int32),
    weights: wp.array(dtype=wp.float32),
    output: wp.array(dtype=wp.vec3),
):
    i = wp.tid()
    vertex = active[i]
    p = positions[vertex]
    start = offsets[vertex]
    end = offsets[vertex + 1]
    average = wp.vec3(0.0, 0.0, 0.0)
    count = end - start
    for edge in range(start, end):
        average = average + positions[neighbors[edge]]
    if count > 0:
        average = average / float(count)
        # Valence normalization keeps extraordinary vertices from receiving a
        # disproportionate impulse while preserving the familiar Laplacian.
        valence_scale = wp.sqrt(6.0 / wp.max(float(count), 1.0))
        factor = wp.clamp(weights[i] * valence_scale, 0.0, 1.0)
        output[i] = p + (average - p) * factor
    else:
        output[i] = p


@wp.kernel
def sculpt_smooth_scatter(
    active: wp.array(dtype=wp.int32),
    compact: wp.array(dtype=wp.vec3),
    positions: wp.array(dtype=wp.vec3),
):
    i = wp.tid()
    positions[active[i]] = compact[i]


if __name__ == "__main__":
    wp.config.cuda_output = "ptx"
    wp.config.ptx_target_arch = 75
    wp.init()
    wp.set_module_options({"fast_math": True})
    # Launch once so Warp materializes the module in its kernel cache.
    device = "cuda:0"
    positions = wp.zeros(2, dtype=wp.vec3, device=device)
    offsets = wp.array([0, 1, 2], dtype=wp.int32, device=device)
    neighbors = wp.array([1, 0], dtype=wp.int32, device=device)
    active = wp.array([0], dtype=wp.int32, device=device)
    weights = wp.array([0.5], dtype=wp.float32, device=device)
    output = wp.zeros(1, dtype=wp.vec3, device=device)
    wp.launch(sculpt_smooth_laplacian, dim=1,
              inputs=[positions, offsets, neighbors, active, weights],
              outputs=[output], device=device)
    wp.launch(sculpt_smooth_scatter, dim=1,
              inputs=[active, output, positions], device=device)
    wp.synchronize()
