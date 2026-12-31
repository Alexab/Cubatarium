"""Source-only outward bounds for the linear-light 2x2 sRGBA8 box family."""

from bisect import bisect_left, bisect_right
from functools import lru_cache


SCALE = 1 << 80


def decoded_interval(code):
    """Enclose the exact normalized sRGB8 decode on an integer fixed-point grid."""
    if code <= 10:
        value, remainder = divmod(SCALE * 25 * code, 255 * 323)
        return value, value + (remainder != 0)
    # ((code/255 + 11/200) / (211/200)) ** (12/5)
    # Solve for floor(SCALE * decoded) with integer comparisons.
    numerator = (200 * code + 2805) ** 12 * SCALE ** 5
    denominator = 53805 ** 12
    low, high = 0, SCALE + 1
    while high - low > 1:
        mid = (low + high) // 2
        if mid ** 5 * denominator <= numerator:
            low = mid
        else:
            high = mid
    return low, low + (low ** 5 * denominator != numerator)


DECODE = tuple(decoded_interval(code) for code in range(256))
MEAN_THRESHOLDS_LOW = tuple(4 * lower for lower, _ in DECODE)
MEAN_THRESHOLDS_HIGH = tuple(4 * upper for _, upper in DECODE)


@lru_cache(maxsize=8192)
def box_rgb(codes):
    """Return outward floor/ceil encoded byte bounds for four source codes."""
    if codes[0] == codes[-1]:
        return codes[0], codes[0]
    if codes[-1] <= 10:
        total = sum(codes)
        return total // 4, (total + 3) // 4
    minimum = sum(DECODE[code][0] for code in codes)
    maximum = sum(DECODE[code][1] for code in codes)
    # Invert the average by comparison to decoded representable bytes. The
    # enclosing thresholds account for numerical error from both operands.
    return (bisect_right(MEAN_THRESHOLDS_HIGH, minimum) - 1,
            bisect_left(MEAN_THRESHOLDS_LOW, maximum))


def reduce_level(width, previous_low, previous_high):
    half = width // 2
    low, high = bytearray(half * half * 4), bytearray(half * half * 4)
    for y in range(half):
        for x in range(half):
            base = 4 * (2 * y * width + 2 * x)
            indices = base, base + 4, base + 4 * width, base + 4 * width + 4
            at = 4 * (y * half + x)
            for channel in range(3):
                lower = tuple(sorted(previous_low[i + channel] for i in indices))
                upper = tuple(sorted(previous_high[i + channel] for i in indices))
                low[at + channel] = box_rgb(lower)[0]
                high[at + channel] = box_rgb(upper)[1]
            low[at + 3] = sum(previous_low[i + 3] for i in indices) // 4
            high[at + 3] = (sum(previous_high[i + 3] for i in indices) + 3) // 4
    return half, half, bytes(low), bytes(high)


def pyramid(atlas):
    """Propagate all per-channel endpoints from the exact authored base level."""
    width, height, source = atlas
    if width != height or width <= 0 or width & (width - 1) or len(source) != 4 * width * height:
        raise ValueError("unsupported square POT source mip atlas")
    levels = [(width, height, source, source)]
    while levels[-1][0] > 1:
        width, _, low, high = levels[-1]
        levels.append(reduce_level(width, low, high))
    return levels


def compare_mips(levels, payload):
    """Check all captured bytes against the outward source-only outer bounds."""
    result = []
    offset = 0
    for index, (width, height, lo, hi) in enumerate(levels):
        measured = payload[offset:offset + len(lo)]
        if len(measured) != len(lo):
            raise ValueError("truncated mip interval comparison payload")
        below = above = max_below = max_above = 0
        first = None
        for i, (lower, actual, upper) in enumerate(zip(lo, measured, hi, strict=True)):
            if actual < lower:
                below += 1
                max_below = max(max_below, lower - actual)
            elif actual > upper:
                above += 1
                max_above = max(max_above, actual - upper)
            else:
                continue
            if first is None:
                first = {"texel_xy": [(i // 4) % width, (i // 4) // width], "channel": "RGBA"[i % 4],
                         "lower": lower, "observed": actual, "upper": upper}
        result.append({"level": index, "size": [width, height], "below": below, "above": above,
                       "maximum_below": max_below, "maximum_above": max_above, "first_exclusion": first})
        offset += len(lo)
    if offset != len(payload):
        raise ValueError("unexpected trailing mip interval comparison bytes")
    return result


def observed_transitions(source_bounds, measured):
    """Check actual parent-child consistency, independently of RGB predictions."""
    comparisons = []
    for index, ((width, _, _, _), parent, child) in enumerate(
            zip(source_bounds[:-1], measured[:-1], measured[1:], strict=True), start=1):
        row, = compare_mips([reduce_level(width, parent, parent)], child)
        comparisons.append({**row, "level": index})
    return comparisons
