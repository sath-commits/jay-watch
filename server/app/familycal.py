"""A family calendar on the watch's School screen.

The server reads one Google Calendar through its "secret address in iCal
format" (CALENDAR_ICS_URL), works out what is on in the next seven days,
repeats included, and adds those as timetable rows next to the Sheet's own.
The watch needs nothing new: a timetable row is a weekday, a start time and a
name, and in a seven day window each weekday is one date.

The address is a secret (anyone holding it can read the calendar): it is never
logged and never leaves this module.

What is left out: all-day events (no time to show), cancelled events, and
anything after the first MAX_ROWS in the window.
"""
from __future__ import annotations

import logging
import re
import threading
from dataclasses import dataclass
from datetime import date, datetime, time, timedelta
from typing import Any, Callable
from zoneinfo import ZoneInfo

import httpx
import icalendar
import recurring_ical_events

from .db import DB

log = logging.getLogger("watch")

MAX_ROWS = 40          # the watch holds 60 timetable rows; the Sheet's come first
MAX_NAME = 28          # as the Sheet's names
MAX_BYTES = 2_000_000  # a calendar bigger than this is not a child's timetable
REFRESH_SECONDS = 15 * 60
WINDOW_DAYS = 7

Row = list[Any]  # [day 1-7 (Monday is 1), minute of the day, name]


def clean_name(text: str) -> str:
    """What the watch's font can draw, in the room it has."""
    plain = "".join(ch if " " <= ch <= "~" else " " for ch in text)
    plain = re.sub(r"\s+", " ", plain).strip()
    if len(plain) > MAX_NAME:
        plain = plain[: MAX_NAME - 3].rstrip() + "..."
    return plain


def rows_for_week(ics_text: str, today: date, tz: ZoneInfo) -> list[Row]:
    """Timed events from `today` for seven days, as timetable rows in local time."""
    cal = icalendar.Calendar.from_ical(ics_text)
    start = datetime.combine(today, time.min, tz)
    end = start + timedelta(days=WINDOW_DAYS)
    rows: list[Row] = []
    seen: set[tuple[int, int, str]] = set()
    for event in recurring_ical_events.of(cal).between(start, end):
        if str(event.get("STATUS", "")).upper() == "CANCELLED":
            continue
        begins = event.get("DTSTART")
        when = getattr(begins, "dt", None)
        if not isinstance(when, datetime):
            continue  # an all-day event
        local = when.replace(tzinfo=tz) if when.tzinfo is None else when.astimezone(tz)
        if not (start <= local < end):
            continue  # began before the window and is still running
        name = clean_name(str(event.get("SUMMARY", "")))
        if not name:
            continue
        key = (local.isoweekday(), local.hour * 60 + local.minute, name)
        if key not in seen:
            seen.add(key)
            rows.append([key[0], key[1], key[2]])
    # Soonest first, so that when there are too many the far end is what goes.
    rows.sort(key=lambda r: (((r[0] - today.isoweekday()) % 7), r[1], r[2]))
    return rows[:MAX_ROWS]


def merge(sheet_rows: list[Row], calendar_rows: list[Row], most: int) -> list[Row]:
    """The Sheet's rows, then the calendar's that fit and are not already there."""
    out = [list(r) for r in sheet_rows]
    have = {(r[0], r[1], r[2]) for r in out}
    for r in calendar_rows:
        if len(out) >= most:
            break
        if (r[0], r[1], r[2]) not in have:
            have.add((r[0], r[1], r[2]))
            out.append(list(r))
    out.sort(key=lambda r: (r[0], r[1]))
    return out


@dataclass(frozen=True)
class CalendarStatus:
    on: bool
    events: int
    error: str
    at: int


class CalendarService:
    """Fetches the calendar at most every 15 minutes and keeps the last good copy."""

    def __init__(self, db: DB, http: httpx.Client, url: str, clock: Callable[[], int]) -> None:
        self.db = db
        self.http = http
        self._url = url.strip()
        self.clock = clock
        self._lock = threading.Lock()
        self._fetched_at = -10**9
        self._events = 0
        if self._url and not self._url.lower().startswith("https://"):
            log.warning("calendar: the address is not https, so it is not used")
            self._url = ""

    @property
    def enabled(self) -> bool:
        return bool(self._url)

    def _refresh(self, now: int) -> None:
        self._fetched_at = now
        try:
            r = self.http.get(self._url, timeout=8.0, follow_redirects=True)  # a sync is waiting on this
            if r.status_code != 200:
                raise ValueError(f"HTTP {r.status_code}")
            if len(r.content) > MAX_BYTES:
                raise ValueError("the calendar is too big")
            text = r.content.decode("utf-8", errors="replace")
            icalendar.Calendar.from_ical(text)  # refuses what is not a calendar
        except Exception as e:  # the address must not reach a log: no str(e) for httpx errors
            reason = str(e) if isinstance(e, ValueError) else type(e).__name__
            log.warning("calendar: read failed: %s", reason)
            self.db.put("cal.error", reason)
            return
        self.db.put("cal.error", "")
        if text != self.db.get("cal.good"):
            self.db.put("cal.good", text)
        self.db.put("cal.at", str(now))

    def rows(self, today: date, tz: ZoneInfo, fetch: bool = True) -> list[Row]:
        if not self.enabled:
            return []
        now = self.clock()
        with self._lock:
            if fetch and now - self._fetched_at >= REFRESH_SECONDS:
                self._refresh(now)
            text = self.db.get("cal.good")
            if not text:
                return []
            try:
                rows = rows_for_week(text, today, tz)
            except Exception as e:
                log.warning("calendar: could not be read as a calendar: %s", type(e).__name__)
                self.db.put("cal.error", type(e).__name__)
                return []
            self._events = len(rows)
            return rows

    def status(self) -> CalendarStatus:
        return CalendarStatus(self.enabled, self._events, self.db.get("cal.error", "") or "",
                              int(self.db.get("cal.at", "0") or 0))
