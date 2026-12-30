"""Parsing of Sheet cells: times, day sets, dates, whole numbers.

Each parser raises ValueError with a plain reason that goes into the email.
"""

from __future__ import annotations

import re
from datetime import date, timedelta
from typing import Any

DAY_NAMES = ["monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"]
EVERY_DAY = 127
WEEKDAYS = 31
WEEKEND = 96

_DAY_ALIASES: dict[str, int] = {"tues": 1, "weds": 2, "thur": 3, "thurs": 3}
for _i, _name in enumerate(DAY_NAMES):
    _DAY_ALIASES[_name] = _i
    _DAY_ALIASES[_name + "s"] = _i
    _DAY_ALIASES[_name[:3]] = _i

_DAY_GROUPS = {
    "every day": EVERY_DAY, "everyday": EVERY_DAY, "daily": EVERY_DAY, "all": EVERY_DAY,
    "all days": EVERY_DAY, "any": EVERY_DAY, "any day": EVERY_DAY,
    "weekdays": WEEKDAYS, "weekday": WEEKDAYS, "school days": WEEKDAYS,
    "weekend": WEEKEND, "weekends": WEEKEND,
}

_MONTHS = {m: i + 1 for i, m in enumerate(
    ["jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"])}

_TIME_12 = re.compile(r"^(\d{1,2})(?:[:.](\d{2}))?(?::\d{2})?\s*([ap])\.?\s*m\.?$")
_TIME_24 = re.compile(r"^(\d{1,2}):(\d{2})(?::\d{2})?$")
_RANGE = re.compile(r"^([a-z]+)(?:\s*-\s*|\s+(?:to|through|thru)\s+)([a-z]+)$")


def cell_str(value: Any) -> str:
    """A cell as trimmed text. Sheets returns strings, fixtures may hold numbers."""
    if value is None:
        return ""
    if isinstance(value, bool):
        return "TRUE" if value else "FALSE"
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    return re.sub(r"\s+", " ", str(value).replace("\u00a0", " ")).strip()


def parse_time(value: Any) -> int | None:
    """Minutes after midnight, or None for a blank cell.

    Accepts "17:00", "5:00 PM", "5pm", "5.30 pm", "noon", "midnight".
    """
    if isinstance(value, float) and 0 <= value < 1:
        return round(value * 1440) % 1440  # a Sheets time serial
    s = cell_str(value).lower()
    if not s:
        return None
    if s == "noon":
        return 720
    if s == "midnight":
        return 0
    m = _TIME_12.match(s)
    if m:
        hour, minute = int(m.group(1)), int(m.group(2) or 0)
        if not 1 <= hour <= 12 or minute > 59:
            raise ValueError(f'"{s}" is not a time')
        return (hour % 12 + (12 if m.group(3) == "p" else 0)) * 60 + minute
    m = _TIME_24.match(s)
    if m:
        hour, minute = int(m.group(1)), int(m.group(2))
        if hour > 23 or minute > 59:
            raise ValueError(f'"{s}" is not a time')
        return hour * 60 + minute
    raise ValueError(f'"{s}" is not a time (write it like 17:00 or 5:00 PM)')


def _day(token: str) -> int:
    try:
        return _DAY_ALIASES[token]
    except KeyError:
        raise ValueError(f'"{token}" is not a day') from None


def parse_day(value: Any) -> int:
    """One day name: 0 Monday to 6 Sunday."""
    s = cell_str(value).lower()
    if not s:
        raise ValueError("the day is empty")
    return _day(s)


def parse_days(value: Any, blank: int = EVERY_DAY) -> int:
    """A day set as a bit mask, bit 0 Monday to bit 6 Sunday.

    Accepts "Every day", "Weekdays", "Weekend", and lists and ranges of day
    names or their 3-letter forms: "Mon, Wed, Fri", "Mon-Fri", "Sat to Mon".
    """
    s = cell_str(value).lower().replace("\u2013", "-").replace("\u2014", "-")
    if not s:
        return blank
    mask = 0
    for part in re.split(r"[,;/&+]|\band\b", s):
        part = part.strip()
        if not part:
            continue
        if part in _DAY_GROUPS:
            mask |= _DAY_GROUPS[part]
            continue
        m = _RANGE.match(part)
        if m:
            first, last = _day(m.group(1)), _day(m.group(2))
            i = first
            while True:
                mask |= 1 << i
                if i == last:
                    break
                i = (i + 1) % 7
        else:
            for token in part.split():
                mask |= 1 << _day(token)
    if not mask:
        raise ValueError(f'"{s}" has no days in it')
    return mask


def _make_date(year: int, month: int, day: int, shown: str) -> date:
    try:
        return date(year, month, day)
    except ValueError:
        raise ValueError(f'"{shown}" is not a real date') from None


def parse_date(value: Any) -> date:
    """ISO ("2027-05-01") and common US forms ("5/1/2027", "May 1, 2027")."""
    if isinstance(value, (int, float)) and not isinstance(value, bool) and 20000 < value < 80000:
        return date(1899, 12, 30) + timedelta(days=int(value))  # a Sheets date serial
    s = cell_str(value)
    if not s:
        raise ValueError("the date is empty")
    m = re.fullmatch(r"(\d{4})[-/.](\d{1,2})[-/.](\d{1,2})", s)
    if m:
        return _make_date(int(m.group(1)), int(m.group(2)), int(m.group(3)), s)
    m = re.fullmatch(r"(\d{1,2})[/-](\d{1,2})[/-](\d{4}|\d{2})", s)
    if m:
        year = int(m.group(3))
        return _make_date(year + 2000 if year < 100 else year, int(m.group(1)), int(m.group(2)), s)
    m = re.fullmatch(r"([A-Za-z]{3,9})\.?\s+(\d{1,2})(?:st|nd|rd|th)?,?\s+(\d{4})", s)
    if m and m.group(1)[:3].lower() in _MONTHS:
        return _make_date(int(m.group(3)), _MONTHS[m.group(1)[:3].lower()], int(m.group(2)), s)
    m = re.fullmatch(r"(\d{1,2})(?:st|nd|rd|th)?[\s-]+([A-Za-z]{3,9})\.?,?[\s-]+(\d{4})", s)
    if m and m.group(2)[:3].lower() in _MONTHS:
        return _make_date(int(m.group(3)), _MONTHS[m.group(2)[:3].lower()], int(m.group(1)), s)
    raise ValueError(f'"{s}" is not a date (write it like 2027-05-01 or 5/1/2027)')


def parse_int(value: Any) -> int | None:
    """A whole number, or None for a blank cell. Negative numbers are returned as is."""
    if isinstance(value, bool):
        raise ValueError(f'"{cell_str(value)}" is not a whole number')
    s = cell_str(value)
    if not s:
        return None
    m = re.fullmatch(r"(-?\d+)(?:\.0+)?", s)
    if not m:
        raise ValueError(f'"{s}" is not a whole number')
    return int(m.group(1))
