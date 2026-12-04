"""VRC01/ICR01 reference policy. No native allocator, mutation or authority."""
from dataclasses import dataclass
from enum import Enum
from typing import Optional

U64 = (1 << 64) - 1
COLOR_CAP = 100_000_000


def u64(n):
    if type(n) is not int or not 0 <= n <= U64:
        raise ValueError("invalid u64")
    return n


def add(*values):
    total = sum(u64(x) for x in values)
    return u64(total)


def mul(a, b):
    return u64(u64(a) * u64(b))


@dataclass(frozen=True)
class Bytes:
    physical: int = 0
    commit: int = 0
    gpu: int = 0
    disk: int = 0

    def values(self):
        return tuple(u64(x) for x in (self.physical, self.commit, self.gpu, self.disk))

    def plus(self, other):
        return Bytes(*(add(a, b) for a, b in zip(self.values(), other.values())))


@dataclass(frozen=True)
class Telemetry:
    # Available physical/commit, GPU budget minus current usage, disk free.
    # All are incremental headroom, not installed capacity. Adapter normalizes.
    available: Bytes
    reserve: Bytes
    outstanding: Bytes  # not yet reflected in telemetry, all scene objects
    stamp_ms: int
    valid: bool = True

    def headroom(self, now_ms, max_age_ms=1000):
        now_ms, stamp = u64(now_ms), u64(self.stamp_ms)
        if self.valid is not True or stamp > now_ms or now_ms - stamp > max_age_ms:
            return None
        return Bytes(*(max(0, a - add(r, p)) for a, r, p in zip(
            self.available.values(), self.reserve.values(), self.outstanding.values())))


class Mode(Enum):
    NATIVE = "native"
    HYBRID = "hybrid"
    VIRTUAL = "virtual"


@dataclass(frozen=True)
class Candidate:
    name: str
    mode: Mode
    preview: bool
    paging: bool
    supported: bool
    # Incremental peak INCLUDING old/new overlap, staging, scratch, undo and
    # all channels. Existing allocations already reflected in telemetry.
    peak: Bytes


@dataclass(frozen=True)
class State:
    current: Optional[str] = None
    switched_ms: int = 0
    pending: Optional[str] = None
    first_ms: int = 0
    last_ms: int = 0
    observations: int = 0


@dataclass(frozen=True)
class Decision:
    action: str  # KEEP, PROPOSE, REFUSE: never an allocation grant
    candidate: Optional[str]
    reason: str
    state: State
    shed_preview: bool = False


def fits(peak, headroom, percent=100):
    return all(p * 100 <= h * percent for p, h in zip(peak.values(), headroom.values()))


def decide(quads, preference, telemetry, candidates, state, now_ms, busy=False,
           min_dwell_ms=2000, sustain_ms=500, max_gap_ms=1000):
    """Pure proposal; caller must revalidate + reserve atomically across objects.
    State.current/switched_ms changes ONLY after external transition success.
    busy covers brush, transaction, writeback and every in-flight lease.
    """
    u64(quads)
    u64(now_ms)
    for x in (min_dwell_ms, sustain_ms, max_gap_ms, state.switched_ms,
              state.first_ms, state.last_ms, state.observations):
        u64(x)
    if preference not in ("off", "auto", "force"):
        raise ValueError("unknown preference")
    if len({c.name for c in candidates}) != len(candidates):
        raise ValueError("duplicate candidate")
    for c in candidates:
        if not c.name or not isinstance(c.mode, Mode):
            raise ValueError("invalid candidate")
        c.peak.values()
    def reset():
        return State(state.current, state.switched_ms)
    headroom = telemetry.headroom(now_ms)
    if headroom is None or state.switched_ms > now_ms or (
            state.pending is not None and not state.first_ms <= state.last_ms <= now_ms):
        return Decision("REFUSE", None, "UNKNOWN_OR_STALE", reset(), True)
    def allowed(c):
        return (c.supported is True and
                (preference != "off" or (c.mode == Mode.NATIVE and not c.preview and not c.paging)) and
                (preference != "force" or c.mode == Mode.VIRTUAL))
    safe = [c for c in candidates if allowed(c) and fits(c.peak, headroom)]
    current = next((c for c in candidates if c.name == state.current), None)
    # Busy never changes mode, even if a different candidate could fit.
    if busy:
        if current is not None and current.supported is True and fits(current.peak, headroom):
            return Decision("KEEP", current.name, "BUSY_NO_TRANSITION", reset())
        return Decision("REFUSE", None, "BUSY_PRESSURE", reset(), True)
    if not safe:
        return Decision("REFUSE", None, "NO_SUPPORTED_SAFE_PATH", reset(), True)
    preferred = (Mode.NATIVE if quads < 10_000_000 else
                 Mode.HYBRID if quads <= 50_000_000 else Mode.VIRTUAL)
    order = {Mode.NATIVE: (Mode.NATIVE, Mode.HYBRID, Mode.VIRTUAL),
             Mode.HYBRID: (Mode.HYBRID, Mode.VIRTUAL, Mode.NATIVE),
             Mode.VIRTUAL: (Mode.VIRTUAL, Mode.HYBRID, Mode.NATIVE)}[preferred]
    safe.sort(key=lambda c: (order.index(c.mode),
                             c.paging != (quads > 200_000_000),
                             c.preview, c.name))
    target = safe[0]
    current_safe = current is not None and current in safe
    if not current_safe:
        # Only a proposal at a quiescent boundary. No assumed reclaim or fallback.
        return Decision("PROPOSE", target.name, "INITIAL_OR_UNSAFE", reset(), current is not None)
    if target == current:
        return Decision("KEEP", current.name, "PREFERRED", reset())
    # Optional changes require 20% headroom plus sustained fresh observations.
    if not fits(target.peak, headroom, 80):
        return Decision("KEEP", current.name, "HEADROOM_HYSTERESIS", reset())
    # Fresh calls are not necessarily fresh telemetry. Count distinct samples,
    # and reject backwards or repeated timestamps as evidence of sustained change.
    stamp = telemetry.stamp_ms
    if state.pending == target.name and stamp == state.last_ms:
        return Decision("KEEP", current.name, "REPEATED_SAMPLE", state)
    continued = (state.pending == target.name and state.last_ms < stamp and
                 stamp - state.last_ms <= max_gap_ms)
    first = state.first_ms if continued else stamp
    observations = add(state.observations, 1) if continued else 1
    pending = State(state.current, state.switched_ms, target.name, first, stamp, observations)
    if (now_ms - state.switched_ms >= min_dwell_ms and
            stamp - first >= sustain_ms and observations >= 2):
        return Decision("PROPOSE", target.name, "SUSTAINED", reset())
    return Decision("KEEP", current.name, "DWELL", pending)


def samples(grids, level):
    if type(level) is not int or not 1 <= level <= 13 or u64(grids) == 0:
        raise ValueError("invalid CCG layout")
    side = (1 << (level - 1)) + 1
    return mul(grids, mul(side, side))


def color_level(grids, requested, existing=None, cap=COLOR_CAP):
    """Uniform independent domain. None means new domain; no implicit reduction.
    Returns (selected level or None, stored samples, reason).
    Layout accounting uses stored CCG samples including duplicated seam samples.
    """
    u64(cap)
    samples(grids, requested)
    old = samples(grids, existing) if existing is not None else 0
    if existing is not None and old > cap:
        return existing, old, "GRANDFATHERED"
    for level in range(max(requested, existing or 1), (existing or 1) - 1, -1):
        count = samples(grids, level)
        if count <= cap:
            return level, count, "AT_REQUEST" if level == requested else "PRESERVE_OR_CAP"
    return None, 0, "NO_ADMISSIBLE_LAYOUT"


def mixed_sample_count(groups):
    """Accounting only: (grid count, uniform level) disjoint whole-grid groups.
    Not an adaptive layout, seam compatibility or ownership proof.
    """
    return add(*(samples(grids, level) for grids, level in groups))
