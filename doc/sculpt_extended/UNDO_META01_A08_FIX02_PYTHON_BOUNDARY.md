# UNDO-META01 A08 FIX02: Python no-Undo ownership

Source candidate: 5103ddb23b7cf1b271716b0475403193c2e33535.

BUILD06 compiled the previous A08 candidate. VALIDATION01 reproduced an orphaned
Sculpt pending step after the default Python Mask Flood Fill, while explicit
Python Undo and the group transaction checks passed.

FIX02 tracks the outer no-Undo call only when the stack starts without a pending
step. Sculpt captures opened within it defer redo retirement. A terminal return
releases its still-pending Sculpt capture; a running modal operation keeps it.
Metadata confirmation in that scope releases its capture rather than forcing a
nested publication. A normal interactive or explicit Python Undo call retains
its native publication protocol. The first-stroke anchor is suppressed only
inside that same scope.

The dedicated native workflow builds the exact candidate and runs both existing
GUI checkpoint fixtures, including a log assertion that Mask Flood Fill leaves
no Sculpt pending step. Linux is a compile and regression gate; Windows and the
full multires Undo/Redo campaign still require native qualification.
No successful native build or test is claimed by this document.

The cancellation releases undo storage, not the already applied live edit.
Retaining redo storage is not a guarantee that a historical redo remains
semantically applicable after an intentionally unrecorded mutation.
