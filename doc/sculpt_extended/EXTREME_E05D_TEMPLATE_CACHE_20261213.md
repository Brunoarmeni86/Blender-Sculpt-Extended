# E05-D — normalized templates and regional seam invalidation
2026-12-13. Detached C++20 reference, no Blender native runtime changes. FULL BSE and FIX02 unchanged.
Source tests/sculpt_extended/extreme_lod_template_reference.cc, commit d091395b1f0333018c6871d881629d125f7e0d9a, exact tested Git blob 2a8a66137278ed8cd3c63a6543d1b94bcb187b5a verified remotely.

## Design
- Fixed table keyed by display exponent and four-bit transition mask. Normalized lattice at display resolution, or one finer when midpoints needed. Shared across grids and compatible full-resolution exponents. Native CCG winding; retain all source sample identities. Cache hit does not regenerate indices or remap table.
- Build uses linear direct lookup over normalized lattice, not a std::map in producer, or an array proportional to full resolution. Predict exact unique site and index counts; separate scratch and cached payload caps. Stable pointers until cache destruction; no eviction, thread safety or GPU ownership in this reference.
- Source logical IDs calculated at use from full grid exponent and normalized site; uint64 checked. No global address table.
- Cached adjacency input; incident seam invalidation expands explicit changed IDs by one hop, sorts/deduplicates local list, leaves output unchanged on invalid ID or cap refusal. Complexity O(k log k) for k dirty entries, not O(all grids). This is only an incident seam check list: real writer closure, normals, corner fans, channels, LOD propagation and native source leases remain separate.
- Budget caps cover vector payload capacities on successful admission; exclude allocator overhead, template metadata, graph and GPU staging, and rely on typical vector allocation behavior. The closure cap counts candidate IDs, not bytes or all source dependencies. No eviction or allocation failure injection.

## Local evidence
g++ 14.2, C++20, -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined: executable passed 128 template configurations (LOD 0..7, all 16 masks), address mapping and cache identity checks, independent ordered map-remap/area oracle, cap and overflow refusals, 2000 local closure scenarios on 100000-node synthetic adjacency. No sanitizer output.
Separate local cross-check combined source functions from E05-B extreme_lod_pages_reference.cc and this file (temporary harness, not committed): 456 valid configurations, full exponent 0..7, exact ordered triangle coordinates after scaling and native winding reversal, PASS. No native CCG object.
Cache payload for 128 templates: 11,671,136 bytes (~11.13 MiB). This is host template payload, not VRAM.
Three local -O3 runs, 200 rebuilds of LOD exponent 6, mask 15: 29.522, 30.1343, 36.505 ms total; 200 existing cache lookups: 0.000990, 0.000622, 0.000776 ms total (sub-microsecond aggregate, timer/optimization-sensitive). Checksum used. Only measures reconstruction vs lookup, NOT full draw/stroke cost or a Blender speedup. No CPU/GPU native measurement.

## Next
E05-E/E06-D: cohesive multi-region frame publication, revision/lease checks and actual upstream backend retirement, then bounded priority prefetch. Native integration on true 5.4 base: actual CCG adjacency under topology lease, cached normalized templates in draw path, validate real seams/corners and all attributes, measure scratch and retained payload independently; exact or previous coherent frame fallback on refusal. Reuse shared upstream IBO/VBO and backend synchronization; no approximate master. Native VS2022 and RTX3080 qualification pending.
