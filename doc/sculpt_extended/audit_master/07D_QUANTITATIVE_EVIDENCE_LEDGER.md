# 07D — Quantitative evidence ledger
2026-12-19. Re-read master 04,05,04A01,07A; historical BC2 run summaries recovered in project context, original archives not re-read. Ratios computed from reported times, not new runs.
| Workload | Reference | Candidate | Ratio | Evidence scope |
|---|---:|---:|---:|---|
| BC2 L5 R1 operator | OFF_V06 34.000s | DEFAULT 7.796s | 4.36x | 24/24 exact reported, internal BSE |
| BC2 L5 R1 wall | OFF_V06 171.021s | DEFAULT 209.419s | 0.817x | whole run slower 22.45%, not operator |
| BC2 L6 operator | OFF_V06 median121.207s | DEFAULT two-run median28.305s | 4.28x | unequal repeats, historical checkpoint, not matched median |
| PP07 Paint radius90 |45.58ms|34.87ms|1.31x|07A historical native report|
| PP07 Paint radius180 |98.59ms|79.27ms|1.24x|07A historical native report|
| PP07 cumulative workload |802.032567ms|658.845733ms|1.217x|17.85% reduction; all brushes ~0.75%, small radius p95 worse|
| Shared IBO logical bytes |255531696|144048|1773.93x|05 master; not VRAM or speed|
| SCP Windows 1 changed/2 dirty |1.6595ms|0.0074ms|224.26x|synthetic kernel only|
| SCP Windows 64 changed/191 dirty |1.6615ms|0.6911ms|2.40x|synthetic kernel only|
| SCP Windows 512 changed/512 dirty |1.6584ms|1.7152ms|0.967x|dense slower|
L5 minimum free RAM reported DEFAULT18.38GiB vs OFF_V06 15.26GiB; difference3.12GiB not peak allocation reduction. L6 OFF_V06 R3 minimum free5.88GiB, OFF R1 6.01GiB; not matched. No 8GiB laptop guarantee. L6 DEFAULT historical 29.033/27.577s, OFF_V06 121.207/398.714/121.126s; anomaly retained, no selective removal. Historical L4/L5 median 4.45x/4.37x per 04, not upstream.
No reliable quantitative upstream baseline for standard Sculpt, Mask, Commit, Undo, ANG01/02/03 native end-to-end or EXTREME S300 recovered here. ANG02 modeled calls and standalone fixtures not native speed. Next retrieve ordinary Sculpt native benchmark artifacts and exact binary/activation receipts. No new tests or functional edits.