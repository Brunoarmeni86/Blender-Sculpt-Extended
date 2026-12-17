# BC2 E01-B/C final validation — 2026-12-17
Source/build 28ef5e143fea. Inspected uploaded E01_BC_RETRY01_20261217_122324_REPORT.zip, SHA256 2092d1a812cdb6074b16ece1b46cf71ab1a8006d39b38e1b5266173d790f189a. ZIP CRC check PASS; campaign.json completed=true, pass=true, failure=null, source_unchanged=true, both levels PASS; all 24 runs exit 0, topology match, empty stderr. Source fixture hashes before/after identical in report. Raw arrays not retained in archive; numerical results are runner evidence, not independent recalculation.
 
| Level | DEFAULT median s | OFF | OFF_V06 | DEFAULT_NO_V06 |
|---|---:|---:|---:|---:|
| L5 | 7.742203 | 33.811600 | 33.987062 | 10.881986 |
| L6 | 27.899992 | 155.475565 | 121.207486 | 40.161926 |

L5 4.37x, L6 5.57x versus internal OFF (not upstream). L6 DEFAULT repetitions 29.033/27.577/27.900; OFF 120.979/155.476/395.292; OFF_V06 121.207/398.714/121.126; DEFAULT_NO_V06 39.900/40.162/185.908. Timing variability retained, cause unverified. V06 combined benefit DEFAULT_NO_V06/DEFAULT 1.41x L5 and 1.44x L6.

24/24 B/C, 288 surfaces, 576 array comparisons, 31,069,719,936 scalar components. DEFAULT and OFF_V06 each 72/72 per level exact including DEFAULT_R1 self-reference; OFF_V06 alone 144/144 across B/C, zero coordinate/normal residual. OFF bitwise L5 4/72 L6 2/72; DEFAULT_NO_V06 0/72 both. L5 OFF max coordinate 4.768e-7 normal component 0.00901312; DEFAULT_NO_V06 4.172e-7 / 0.01248693. L6 OFF 9.537e-7 / 0.04418606; DEFAULT_NO_V06 5.960e-7 / 0.03808010. Non-V06 residual acceptance REVIEW_REQUIRED, not angular errors. Earlier L4 checkpoint 12/12 gives cumulative 36/36, 432 surfaces, 864 comparisons, 32,623,207,488 components (L4 historical, not re-inspected here).
 
E01 execution gate PASS. Persistence and internal grid payload certified=false. E02 save/reopen, E03 HR Mask/Hidden, F01 interactive Undo/Redo, RNA startup errors and clean build remain. Freeze all 17 default-on subdivision flags unchanged; no production code changes.