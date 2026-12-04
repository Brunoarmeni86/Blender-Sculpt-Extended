# AUDIT11-F3 — one build and full native campaign

Use the existing checked Visual Studio 2022 incremental build helper, fresh install path, executable hash check, then run factory L4 and fixture L7 from the same binary. No source reset, no overwrite of previous installs or input fixture. Explicit expected commit is required. The default paths match the prior T15 launcher; override if the local build tree was moved.

Lifetime diagnostics now also observe exclusive reservations during CCG rebind and derived-cache eviction. Existing brush batch semantics remain unchanged. The native scalar validator checks the complete sidecar sequence/footer and rejects lifecycle conflict events. This observes conflicts, does not pin memory or close all writer routes. Avoid emitting transaction trace when the probe is disabled. A failed extended Python phase records its own failure instead of erasing a successfully completed scalar phase. Native crash still fails the process.

Run the PowerShell wrapper from the updated source with -ExpectedCommit <full sha>. Use the whole T153_AUDIT11_BUILD_AND_TEST_* report (keep large generated blend copies locally if upload size is prohibitive). Native compile and matrix are not yet executed. Active geometry/polypaint/face-set edits, UI scalar Undo/autokey, animation with dirty sculpt and full lifetime exclusion remain open. No R4/E3 authorization.
