"""Small helpers shared by the modules: JSON, masking, ids, local time."""

from __future__ import annotations

import json
from datetime import date, datetime, time, timedelta
from typing import Any
from zoneinfo import ZoneInfo

DOW = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]


def dumps(obj: Any) -> str:
    """Compact JSON, UTF-8 kept as is (every byte is radio time)."""
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=False)


def mask(value: str | None) -> str:
    """Hide all but the last two characters of a phone number or id."""
    s = str(value or "")
    return "*" * max(len(s) - 2, 0) + s[-2:]


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def utc_offset(tz: ZoneInfo, ts: int) -> int:
    off = datetime.fromtimestamp(ts, tz).utcoffset()
    return int(off.total_seconds()) if off else 0


def next_transition(tz: ZoneInfo, now: int, horizon_days: int = 400) -> tuple[int, int] | None:
    """The next change of the UTC offset after `now`: (utc_seconds, new_offset)."""
    current = utc_offset(tz, now)
    lo = now
    for _ in range(horizon_days):
        hi = lo + 86400
        if utc_offset(tz, hi) != current:
            while hi - lo > 1:
                mid = (lo + hi) // 2
                if utc_offset(tz, mid) == current:
                    lo = mid
                else:
                    hi = mid
            return hi, utc_offset(tz, hi)
        lo = hi
    return None


def local(ts: int, tz: ZoneInfo) -> datetime:
    return datetime.fromtimestamp(ts, tz)


def day_start(day: date, tz: ZoneInfo) -> int:
    """UTC seconds of local midnight at the start of `day`."""
    return int(datetime.combine(day, time(0, 0), tzinfo=tz).timestamp())


def day_bounds(day: date, tz: ZoneInfo) -> tuple[int, int]:
    return day_start(day, tz), day_start(day + timedelta(days=1), tz)


def at_minutes(day: date, minutes: int, tz: ZoneInfo) -> int:
    """UTC seconds of a local time of day given as minutes after midnight."""
    return int(datetime.combine(day, time(minutes // 60, minutes % 60), tzinfo=tz).timestamp())


def fmt_minutes(minutes: int) -> str:
    """510 -> '8:30 AM'."""
    h, m = divmod(minutes % 1440, 60)
    return f"{(h + 11) % 12 + 1}:{m:02d} {'AM' if h < 12 else 'PM'}"


def fmt_clock(ts: int, tz: ZoneInfo) -> str:
    d = local(ts, tz)
    return fmt_minutes(d.hour * 60 + d.minute)


def fmt_when(ts: int, tz: ZoneInfo, today: date | None = None) -> str:
    """'5:42 PM' for today, 'Thu 5:42 PM' for another day."""
    d = local(ts, tz)
    clock = fmt_minutes(d.hour * 60 + d.minute)
    return clock if today is not None and d.date() == today else f"{DOW[d.weekday()]} {clock}"


def join_names(names: list[str]) -> str:
    return ", ".join(names)
