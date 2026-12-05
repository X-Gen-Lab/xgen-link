"""Integer-microsecond interval model for T2 residence, T3 age and T4 windows."""

U64_MAX = (1 << 64) - 1


class NoEvidence(ValueError):
    """The declared observations cannot certify this operation."""


def timestamp(value):
    if type(value) is not int or not 0 <= value <= U64_MAX:
        raise NoEvidence("time outside its monotonic domain")
    return value


def adopt(upper, lifetime):
    return timestamp(upper) < timestamp(lifetime)


def t2_upper(sample_to_anchor, anchor, now, elapsed_error):
    if timestamp(now) < timestamp(anchor):
        raise NoEvidence("local clock moved backwards")
    return timestamp(timestamp(sample_to_anchor) + (now - anchor) + timestamp(elapsed_error))


class ClockMap:
    """Offset translates source to destination. Calibration stamps belong to two monotonic clocks."""

    def __init__(self, capture, mode):
        t1, t2, t3, t4 = map(timestamp, capture["stamps"])
        error = timestamp(capture["pair_error"])
        if t1 > t4 or t2 > t3 or mode not in ("rtt", "directed"):
            raise NoEvidence("invalid calibration capture")
        # With nonnegative transit, t3-t4 <= offset <= t2-t1. The declared
        # pair error includes stamp precision and clock change during the exchange.
        lower, upper = t3 - t4 - error, t2 - t1 + error
        if mode == "directed":
            forward, reverse = capture["forward"], capture["reverse"]
            if forward is None or reverse is None:
                raise NoEvidence("directional transit bounds missing")
            fmin, fmax = map(timestamp, forward)
            rmin, rmax = map(timestamp, reverse)
            if fmin > fmax or rmin > rmax:
                raise NoEvidence("inverted delay interval")
            lower = max(t2 - t1 - fmax, t3 - t4 + rmin) - error
            upper = min(t2 - t1 - fmin, t3 - t4 + rmax) + error
        if lower > upper:
            raise NoEvidence("timestamps and delay evidence are inconsistent")
        self.lower, self.upper = lower, upper
        self.source_anchor, self.target_anchor = t4, t3
        self.epoch = capture["epoch"]
        self.valid_us = timestamp(capture["valid_us"])
        self.ppm = timestamp(capture.get("relative_ppm"))
        if self.ppm > 1_000_000 or self.epoch <= 0:
            raise NoEvidence("invalid epoch or clock-rate bound")

    def lifetime(self, quality, hold_us):
        if quality == "locked":
            return self.valid_us
        if quality == "holdover" and hold_us is not None:
            return min(self.valid_us, timestamp(hold_us))
        raise NoEvidence("no bounded holdover")

    def offset(self, source, target_now, epoch, quality, hold_us):
        elapsed = max(timestamp(source) - self.source_anchor,
                      timestamp(target_now) - self.target_anchor)
        if epoch != self.epoch or source < self.source_anchor or target_now < self.target_anchor:
            raise NoEvidence("observation outside the calibration epoch")
        if elapsed >= self.lifetime(quality, hold_us):
            raise NoEvidence("time mapping expired")
        # The drift bound is expressed against either reference clock. Round the
        # error up, including when a single fractional microsecond has elapsed.
        growth = (elapsed * self.ppm + 999_999) // 1_000_000
        return self.lower - growth, self.upper + growth

    def age(self, source, now, epoch, quality, hold_us, reading_error):
        lo, hi = self.offset(source, now, epoch, quality, hold_us)
        error = timestamp(reading_error)
        timestamp(now - error)
        timestamp(now + error)
        timestamp(source + lo)
        timestamp(source + hi)
        lower = now - (source + hi) - error
        upper = timestamp(now - (source + lo) + error)
        return max(0, lower), upper


def scheduled(clock, start, width, checked_at, frame, quality, hold_us):
    """Charge both boundary uncertainties plus 20 us of gate and 15 us of driver jitter."""
    end = timestamp(start + timestamp(width))
    if timestamp(frame) == 0 or width == 0:
        raise NoEvidence("empty reservation")
    start_lo, start_hi = clock.offset(start, checked_at, clock.epoch, quality, hold_us)
    end_lo, end_hi = clock.offset(end, checked_at, clock.epoch, quality, hold_us)
    if checked_at > timestamp(start + start_lo):
        raise NoEvidence("reservation has already started")
    jitter = 20 + 15
    valid_until = timestamp(clock.target_anchor + clock.lifetime(quality, hold_us))
    if timestamp(end + end_hi + jitter) >= valid_until:
        raise NoEvidence("mapping does not cover the reservation")
    left_guard = (start_hi - start_lo + 1) // 2 + jitter
    right_guard = (end_hi - end_lo + 1) // 2 + jitter
    usable = max(0, width - left_guard - right_guard)
    return left_guard, right_guard, usable, frame <= usable
