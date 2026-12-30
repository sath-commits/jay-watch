"""The Google Sheet: read, validate, and turn into the watch's config.

`build_config` is pure (no network, no clock): raw tab values in, config and
problems out. `SheetService` wraps it with the fetch, the 60 second cache, the
last good version kept in SQLite and the problem emails.

    python -m app.sheet --check data/sheet_default.json
"""

from __future__ import annotations

import argparse
import hashlib
import html
import json
import logging
import re
import sys
import threading
from dataclasses import asdict, dataclass
from datetime import date, datetime, timedelta
from pathlib import Path
from typing import Any, Callable, Protocol
from zoneinfo import ZoneInfo

from .config import CHILD_START
from .db import DB
from .parse import WEEKDAYS, cell_str, parse_date, parse_day, parse_days, parse_int, parse_time
from .util import crc16, dumps

log = logging.getLogger("sheet")

Tabs = dict[str, list[list[Any]]]

HEADERS: dict[str, list[str]] = {
    "Activities": ["Name", "Group", "Kind", "Minutes", "Days", "Remind at", "Weekly target"],
    "Rewards": ["Ticket", "Peanuts", "Allowed days", "Max per week"],
    "Timetable": ["Day", "Start", "Name"],
    "Countdowns": ["Name", "Date"],
    "Settings": ["Setting", "Value"],
}
TAB_NAMES = list(HEADERS)
# Peanuts the parents give by hand. The tab is optional, and nothing in it can
# stop the rest of the Sheet from being used.
BONUS = "Bonus"
BONUS_HEADERS = ["Date", "Peanuts", "What for"]
# Real treats the weekly egg can hold. Optional in the same way.
EGGS = "Eggs"
EGGS_HEADER = "Treat"

# Limits the watch relies on (docs/protocol.md).
MAX_ACTIVITIES = 24
MAX_REWARDS = 12
MAX_TIMETABLE = 60
MAX_COUNTDOWNS = 8
MAX_TREATS = 12
MAX_WEEKLY_TARGETS = 3
MAX_NAME = 28

# Ranges this server enforces so a typo cannot reach the watch.
MAX_MINUTES = 600
MAX_PEANUTS = 255   # the watch keeps a price in one byte
MAX_PER_WEEK = 99
MAX_TARGET = 7
MAX_BONUS = 50      # peanuts in one Bonus row
MAX_WHY = 40        # letters of the reason the watch shows
BONUS_DAYS = 7      # how old a Bonus row may be and still be given

GROUPS = {"must do": 0, "practice": 1, "track only": 2}
KINDS = {"tick": 0, "timer": 1}
ALLOWED_DAYS = {"": 0, "any": 0, "weekend": 1}
BRIGHTNESS = {"low": 0, "mid": 1, "medium": 1, "high": 2}

SETTING_NAMES = [
    "School quiet start", "School quiet end", "School days",
    "Bedtime quiet start", "Bedtime quiet end", "Wake-up alarm", "Bedtime alarm",
    "Must-do deadline", "Rest days per week", "Default brightness",
    "Screen timeout seconds", "Snake minutes per day", "Math level", "Muse chat", "Time zone",
]
_SETTING_KEYS = {name.lower(): name for name in SETTING_NAMES}

DEFAULT_TABS_PATH = Path(__file__).resolve().parent.parent / "data" / "sheet_default.json"


@dataclass(frozen=True)
class Problem:
    tab: str
    row: int  # the row number as the Sheet shows it (the header is row 1); 0 for the whole tab
    cells: list[str]
    reason: str
    fatal: bool  # True: the new version is rejected. False: the row is left out and reported


@dataclass(frozen=True)
class Built:
    cfg: dict[str, Any] | None  # None when a fatal problem rejects this version
    problems: list[Problem]
    tz_name: str | None  # the Sheet's "Time zone" setting, when valid


def stable_id(name: str, taken: set[int]) -> int:
    """A 16-bit id from the lowercased trimmed name: never 0, +1 on a collision."""
    value = crc16(cell_str(name).lower().encode("utf-8")) or 1
    while value in taken:
        value = value % 65535 + 1
    taken.add(value)
    return value


def snake_minutes(name: str) -> int:
    """Extra game minutes a ticket grants (Snake and the maze share them).

    Its name has a number of minutes and says they are for "Snake", or for "game" or
    "games" right after the minutes. A "20 min board game" is not watch time.
    """
    if "snake" not in name.lower() and not re.search(
            r"\d+\s*(?:more\s+|extra\s+)?min(?:ute)?s?\s+(?:of\s+)?(?:more\s+|extra\s+)?games?\b",
            name, re.IGNORECASE):
        return 0
    m = re.search(r"(\d+)\s*(?:more\s+|extra\s+)?min", name, re.IGNORECASE)
    return int(m.group(1)) if m else 0


def config_rev(cfg: dict[str, Any]) -> str:
    """First 8 hex of the SHA-256 of the canonical config JSON without `rev`."""
    body = {k: v for k, v in cfg.items() if k != "rev"}
    canonical = json.dumps(body, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
    return hashlib.sha256(canonical.encode("utf-8")).hexdigest()[:8]


class _Tab:
    """One tab's rows, addressed by header name, with its problems."""

    def __init__(self, tabs: Tabs, name: str, problems: list[Problem]) -> None:
        self.name = name
        self.problems = problems
        self.rows: list[tuple[int, list[str], dict[str, Any]]] = []
        values = tabs.get(name)
        if values is None:
            self.fatal(0, [], f'The tab "{name}" is missing')
            return
        if not values or not any(cell_str(c) for c in values[0]):
            self.fatal(1, [], f'Row 1 of "{name}" must hold the column names: ' + " | ".join(HEADERS[name]))
            return
        header = [cell_str(c).lower() for c in values[0]]
        columns: dict[str, int] = {}
        for wanted in HEADERS[name]:
            if wanted.lower() in header:
                columns[wanted] = header.index(wanted.lower())
            else:
                self.fatal(1, [cell_str(c) for c in values[0]], f'The column "{wanted}" is missing from row 1')
        if len(columns) != len(HEADERS[name]):
            return
        for index, raw in enumerate(values[1:], start=2):
            cells = [cell_str(c) for c in raw]
            if not any(cells):
                continue  # a fully blank row
            record = {h: (raw[i] if i < len(raw) else "") for h, i in columns.items()}
            shown = [cell_str(record[h]) for h in HEADERS[name]]
            self.rows.append((index, shown, record))

    def fatal(self, row: int, cells: list[str], reason: str) -> None:
        self.problems.append(Problem(self.name, row, cells, reason, True))

    def ignored(self, row: int, cells: list[str], reason: str) -> None:
        self.problems.append(Problem(self.name, row, cells, reason, False))


def _name(value: Any, what: str, errors: list[str]) -> str:
    name = cell_str(value)
    if not name:
        errors.append(f"{what} is empty")
    elif len(name) > MAX_NAME:
        errors.append(f"{what} is {len(name)} characters long (the most is {MAX_NAME})")
    return name


def _number(value: Any, what: str, errors: list[str], *, low: int, high: int, blank: int | None) -> int:
    """A whole number in [low, high]. `blank` is the value of an empty cell, None if required."""
    try:
        number = parse_int(value)
    except ValueError as e:
        errors.append(f"{what}: {e}")
        return 0
    if number is None:
        if blank is None:
            errors.append(f"{what} is empty")
            return 0
        return blank
    if number < 0:
        errors.append(f"{what} is negative")
    elif not low <= number <= high:
        errors.append(f"{what} must be between {low} and {high}")
    return number


def _time(value: Any, what: str, errors: list[str]) -> int:
    """Minutes after midnight, -1 for a blank cell."""
    try:
        minutes = parse_time(value)
    except ValueError as e:
        errors.append(f"{what}: {e}")
        return -1
    return -1 if minutes is None else minutes


def _activities(tabs: Tabs, problems: list[Problem]) -> list[dict[str, Any]]:
    tab = _Tab(tabs, "Activities", problems)
    out: list[dict[str, Any]] = []
    seen: set[str] = set()
    taken: set[int] = set()
    targets = 0
    for row, cells, r in tab.rows:
        errors: list[str] = []
        name = _name(r["Name"], "Name", errors)
        if name and name.lower() in seen:
            errors.append(f'The name "{name}" is used twice')
        group = GROUPS.get(cell_str(r["Group"]).lower())
        if group is None:
            errors.append(f'Group "{cell_str(r["Group"])}" is not one of Must do, Practice, Track only')
        kind = KINDS.get(cell_str(r["Kind"]).lower())
        if kind is None:
            errors.append(f'Kind "{cell_str(r["Kind"])}" is not Timer or Tick')
        minutes = _number(r["Minutes"], "Minutes", errors, low=0, high=MAX_MINUTES, blank=0)
        if kind == 1 and minutes <= 0 and not any(e.startswith("Minutes") for e in errors):
            errors.append("A Timer needs Minutes above 0")
        try:
            days = parse_days(r["Days"])
        except ValueError as e:
            errors.append(f"Days: {e}")
            days = 0
        remind = _time(r["Remind at"], "Remind at", errors)
        target = _number(r["Weekly target"], "Weekly target", errors, low=0, high=MAX_TARGET, blank=0)
        if errors:
            tab.fatal(row, cells, "; ".join(errors))
            continue
        seen.add(name.lower())
        if len(out) >= MAX_ACTIVITIES:
            tab.ignored(row, cells, f"More than {MAX_ACTIVITIES} activities: this row is left out")
            continue
        if target > 0:
            targets += 1
            if targets > MAX_WEEKLY_TARGETS:
                tab.ignored(row, cells, f"More than {MAX_WEEKLY_TARGETS} activities have a weekly target: "
                                        "this target is ignored (the activity itself still shows)")
                target = 0
        out.append({"id": stable_id(name, taken), "n": name, "g": group, "k": kind,
                    "m": minutes if kind == 1 else 0, "d": days, "at": remind, "wk": target})
    return out


def _rewards(tabs: Tabs, problems: list[Problem]) -> list[dict[str, Any]]:
    tab = _Tab(tabs, "Rewards", problems)
    out: list[dict[str, Any]] = []
    seen: set[str] = set()
    taken: set[int] = set()
    for row, cells, r in tab.rows:
        errors: list[str] = []
        name = _name(r["Ticket"], "Ticket", errors)
        if name and name.lower() in seen:
            errors.append(f'The ticket "{name}" is listed twice')
        peanuts = _number(r["Peanuts"], "Peanuts", errors, low=0, high=MAX_PEANUTS, blank=None)
        weekend = ALLOWED_DAYS.get(cell_str(r["Allowed days"]).lower())
        if weekend is None:
            errors.append(f'Allowed days "{cell_str(r["Allowed days"])}" is not Any or Weekend')
        most = _number(r["Max per week"], "Max per week", errors, low=0, high=MAX_PER_WEEK, blank=0)
        if errors:
            tab.fatal(row, cells, "; ".join(errors))
            continue
        seen.add(name.lower())
        if len(out) >= MAX_REWARDS:
            tab.ignored(row, cells, f"More than {MAX_REWARDS} tickets: this row is left out")
            continue
        out.append({"id": stable_id(name, taken), "n": name, "p": peanuts, "we": weekend,
                    "mx": most, "fx": snake_minutes(name)})
    return out


def _timetable(tabs: Tabs, problems: list[Problem]) -> list[list[Any]]:
    tab = _Tab(tabs, "Timetable", problems)
    out: list[list[Any]] = []
    for row, cells, r in tab.rows:
        errors: list[str] = []
        try:
            day = parse_day(r["Day"]) + 1
        except ValueError as e:
            errors.append(f"Day: {e}")
            day = 0
        start = _time(r["Start"], "Start", errors)
        if start < 0 and not any(e.startswith("Start") for e in errors):
            errors.append("Start is empty")
        name = _name(r["Name"], "Name", errors)
        if errors:
            tab.fatal(row, cells, "; ".join(errors))
        elif len(out) >= MAX_TIMETABLE:
            tab.ignored(row, cells, f"More than {MAX_TIMETABLE} timetable rows: this row is left out")
        else:
            out.append([day, start, name])
    out.sort(key=lambda entry: (entry[0], entry[1]))  # stable: Sheet order within a slot
    return out


def _countdowns(tabs: Tabs, today: date, problems: list[Problem]) -> list[list[Any]]:
    tab = _Tab(tabs, "Countdowns", problems)
    out: list[list[Any]] = []
    for row, cells, r in tab.rows:
        errors: list[str] = []
        name = _name(r["Name"], "Name", errors)
        when = today
        try:
            when = parse_date(r["Date"])
        except ValueError as e:
            errors.append(f"Date: {e}")
        if errors:
            tab.fatal(row, cells, "; ".join(errors))
        elif when < today:
            continue  # past dates are left out, silently
        elif len(out) >= MAX_COUNTDOWNS:
            tab.ignored(row, cells, f"More than {MAX_COUNTDOWNS} countdowns: this row is left out")
        else:
            out.append([name, when.year * 10000 + when.month * 100 + when.day])
    return out


def _bonus_date(value: Any, today: date) -> date:
    """As parse_date, and "12/25" too: the year that puts it nearest today."""
    m = re.fullmatch(r"(\d{1,2})[/-](\d{1,2})", cell_str(value))
    if not m:
        return parse_date(value)
    near = []
    for year in (today.year - 1, today.year, today.year + 1):
        try:
            near.append(parse_date(f"{year}-{m.group(1)}-{m.group(2)}"))
        except ValueError:
            continue
    if not near:
        raise ValueError(f'"{cell_str(value)}" is not a date (write it like 12/25/2026)')
    return min(near, key=lambda d: abs((d - today).days))


def read_bonus(tabs: Tabs, today: date) -> tuple[list[tuple[date, int, str]], list[Problem]]:
    """The Bonus rows to give: (day, peanuts, what she did), in Sheet order.

    0 peanuts is a free treat: a card and nothing else. A row with an empty cell is still being typed and is skipped without a
    word. So are days to come and rows over a week old.
    """
    out: list[tuple[date, int, str]] = []
    problems: list[Problem] = []
    rows = tabs.get(BONUS) or []
    if not rows:
        return out, problems
    header = [cell_str(c).lower() for c in rows[0]]
    if any(h.lower() not in header for h in BONUS_HEADERS):
        problems.append(Problem(BONUS, 1, [cell_str(c) for c in rows[0]],
                                "Row 1 must hold the column names: " + " | ".join(BONUS_HEADERS), False))
        return out, problems
    columns = [header.index(h.lower()) for h in BONUS_HEADERS]
    for index, raw in enumerate(rows[1:], start=2):
        when, count, why = (raw[c] if c < len(raw) else "" for c in columns)
        cells = [cell_str(when), cell_str(count), cell_str(why)]
        if not all(cells):
            continue
        errors: list[str] = []
        day = today
        try:
            day = _bonus_date(when, today)
        except ValueError as e:
            errors.append(f"Date: {e}")
        n = _number(count, "Peanuts", errors, low=0, high=MAX_BONUS, blank=None)
        if errors:
            problems.append(Problem(BONUS, index, cells, "; ".join(errors), False))
        elif today - timedelta(days=BONUS_DAYS) <= day <= today:
            out.append((day, n, cells[2] if len(cells[2]) <= MAX_WHY else cells[2][:MAX_WHY - 3].rstrip() + "..."))
    return out, problems


def _treats(tabs: Tabs, problems: list[Problem]) -> list[dict[str, Any]]:
    """The Eggs tab: one treat a row. A bad row is left out and never holds up the rest."""
    rows = tabs.get(EGGS) or []
    if not rows:
        return []
    header = [cell_str(c).lower() for c in rows[0]]
    if EGGS_HEADER.lower() not in header:
        problems.append(Problem(EGGS, 1, [cell_str(c) for c in rows[0]],
                                f"Row 1 must hold the column name: {EGGS_HEADER}", False))
        return []
    column = header.index(EGGS_HEADER.lower())
    out: list[dict[str, Any]] = []
    seen: set[str] = set()
    taken: set[int] = set()
    for index, raw in enumerate(rows[1:], start=2):
        cell = cell_str(raw[column]) if column < len(raw) else ""
        if not cell:
            continue
        errors: list[str] = []
        name = _name(cell, "Treat", errors)
        if name.lower() in seen:
            errors.append(f'The treat "{name}" is listed twice')
        elif len(out) >= MAX_TREATS:
            errors.append(f"More than {MAX_TREATS} treats: this row is left out")
        if errors:
            problems.append(Problem(EGGS, index, [cell], "; ".join(errors), False))
            continue
        seen.add(name.lower())
        out.append({"id": stable_id(name, taken), "n": name, "fx": snake_minutes(name)})
    return out


def _quiet(start: int, end: int, what: str, row: int, cells: list[str], tab: _Tab) -> list[int]:
    if (start < 0) != (end < 0):
        tab.fatal(row, cells, f"{what}: quiet hours need both a start and an end")
    elif start >= 0 and start == end:
        tab.fatal(row, cells, f"{what}: the start and the end are the same time")
    return [start, end] if start >= 0 and end >= 0 else [-1, -1]


def _settings(tabs: Tabs, problems: list[Problem]) -> tuple[dict[str, Any], str | None]:
    tab = _Tab(tabs, "Settings", problems)
    raw: dict[str, Any] = {}
    rows: dict[str, int] = {}
    cells_of: dict[str, list[str]] = {}
    for row, cells, r in tab.rows:
        key = _SETTING_KEYS.get(cell_str(r["Setting"]).lower())
        if key is None:
            tab.fatal(row, cells, f'"{cell_str(r["Setting"])}" is not a setting. The settings are: '
                      + ", ".join(SETTING_NAMES))
        elif key in raw:
            tab.fatal(row, cells, f'The setting "{key}" is listed twice')
        else:
            raw[key], rows[key], cells_of[key] = r["Value"], row, cells

    def check(key: str, convert: Callable[[Any, list[str]], Any], default: Any) -> Any:
        if key not in raw or not cell_str(raw[key]):
            return default
        errors: list[str] = []
        value = convert(raw[key], errors)
        if errors:
            tab.fatal(rows[key], cells_of[key], "; ".join(errors))
            return default
        return value

    def a_time(key: str) -> int:
        return int(check(key, lambda v, e: _time(v, key, e), -1))

    def a_number(key: str, low: int, high: int, default: int) -> int:
        return int(check(key, lambda v, e: _number(v, key, e, low=low, high=high, blank=default), default))

    def school_days(value: Any, errors: list[str]) -> int:
        try:
            return parse_days(value, blank=WEEKDAYS)
        except ValueError as e:
            errors.append(f"School days: {e}")
            return WEEKDAYS

    def brightness(value: Any, errors: list[str]) -> int:
        level = BRIGHTNESS.get(cell_str(value).lower())
        if level is None:
            errors.append(f'Default brightness "{cell_str(value)}" is not Low, Mid or High')
        return level or 0

    def math_level(value: Any, errors: list[str]) -> int:
        s = cell_str(value).lower()
        m = re.fullmatch(r"(?:level\s*)?([1-5])", s)
        if s != "auto" and not m:
            errors.append(f'Math level "{cell_str(value)}" is not Auto or Level 1 to Level 5')
        return int(m.group(1)) if m else 0

    def muse_chat(value: Any, errors: list[str]) -> int:
        chat = re.fullmatch(r"(main|side)(?:\s*chat)?", cell_str(value).lower())
        if chat is None:
            errors.append(f'Muse chat "{cell_str(value)}" is not Main or Side')
        return int(chat is not None and chat.group(1) == "side")

    def time_zone(value: Any, errors: list[str]) -> str | None:
        try:
            return ZoneInfo(cell_str(value)).key
        except Exception:
            errors.append(f'Time zone "{cell_str(value)}" is not a known zone (write it like America/Los_Angeles)')
            return None

    def quiet(first: str, last: str, what: str) -> list[int]:
        row = rows.get(first, rows.get(last, 0))
        return _quiet(a_time(first), a_time(last), what, row, cells_of.get(first, []) + cells_of.get(last, []), tab)

    out = {
        "qs": quiet("School quiet start", "School quiet end", "School quiet hours"),
        "qsd": check("School days", school_days, WEEKDAYS),
        "qb": quiet("Bedtime quiet start", "Bedtime quiet end", "Bedtime quiet hours"),
        "wake": a_time("Wake-up alarm"),
        "bed": a_time("Bedtime alarm"),
        "dl": a_time("Must-do deadline"),
        "rest": a_number("Rest days per week", 0, 7, 1),
        "bri": check("Default brightness", brightness, 1),
        "scr": a_number("Screen timeout seconds", 3, 60, 5),
        "snk": a_number("Snake minutes per day", 0, 120, 10),
        "mth": check("Math level", math_level, 0),
    }
    if check("Muse chat", muse_chat, 0):
        out["mus"] = 1
    return out, check("Time zone", time_zone, None)


def build_config(tabs: Tabs, today: date) -> Built:
    """Raw tab values -> (config, problems). No network and no clock."""
    problems: list[Problem] = []
    cfg: dict[str, Any] = {"rev": ""}
    cfg["act"] = _activities(tabs, problems)
    cfg["rew"] = _rewards(tabs, problems)
    cfg["tt"] = _timetable(tabs, problems)
    cfg["cd"] = _countdowns(tabs, today, problems)
    cfg["set"], tz_name = _settings(tabs, problems)
    treats = _treats(tabs, problems)
    if treats:
        cfg["egg"] = treats
    cfg["rev"] = config_rev(cfg)
    order = {name: i for i, name in enumerate(TAB_NAMES)}
    problems.sort(key=lambda p: (order.get(p.tab, 99), p.row))
    if any(p.fatal for p in problems):
        return Built(None, problems, tz_name)
    return Built(cfg, problems, tz_name)


def build(tabs: Tabs, today: date) -> tuple[dict[str, Any] | None, list[Problem]]:
    """The same as `build_config`, as a plain (cfg, problems) pair."""
    built = build_config(tabs, today)
    return built.cfg, built.problems


def read_time_zone(tabs: Tabs) -> str | None:
    """The Sheet's "Time zone" setting, if it is there and valid."""
    for row in (tabs.get("Settings") or [])[1:]:
        if len(row) >= 2 and cell_str(row[0]).lower() == "time zone" and cell_str(row[1]):
            try:
                return ZoneInfo(cell_str(row[1])).key
            except Exception:
                return None
    return None


def default_tabs() -> Tabs:
    """The built-in starting rows."""
    tabs: Tabs = json.loads(DEFAULT_TABS_PATH.read_text(encoding="utf-8"))
    return tabs


def problems_hash(problems: list[Problem]) -> str:
    if not problems:
        return ""
    canonical = json.dumps(sorted([p.tab, p.row, p.cells, p.reason, p.fatal] for p in problems),
                           ensure_ascii=False)
    return hashlib.sha256(canonical.encode("utf-8")).hexdigest()


def problems_email(problems: list[Problem]) -> tuple[str, str]:
    """Subject and HTML for a problem report."""
    rejected = any(p.fatal for p in problems)
    count = len(problems)
    subject = f"{CHILD_START}'s watch: {count} problem{'s' if count != 1 else ''} in the Sheet"
    if rejected:
        lead = ("The Sheet has a row the watch cannot use, so the watch keeps the last good version "
                "until it is fixed.")
    else:
        lead = "The Sheet was accepted. These rows were left out or trimmed:"
    rows = []
    for p in problems:
        where = f"row {p.row}" if p.row else "whole tab"
        kind = "Stops the update" if p.fatal else "Left out"
        cells = " | ".join(c if c else "(blank)" for c in p.cells)
        rows.append(
            "<tr>" + "".join(
                f'<td style="border:1px solid #ccc;padding:6px 8px;vertical-align:top">{html.escape(x)}</td>'
                for x in (p.tab, where, cells, p.reason, kind)
            ) + "</tr>")
    head = "".join(f'<th style="border:1px solid #ccc;padding:6px 8px;text-align:left;background:#f3f3f3">{h}</th>'
                   for h in ("Tab", "Row", "What the row says", "Reason", "Effect"))
    body = (f'<div style="font-family:Arial,sans-serif;font-size:14px;color:#222">'
            f"<p>{html.escape(lead)}</p>"
            f'<table style="border-collapse:collapse">{"<tr>" + head + "</tr>"}{"".join(rows)}</table>'
            f"<p>The server checks the Sheet again at every sync and writes once more when this list changes.</p>"
            f"</div>")
    return subject, body


ALL_CLEAR_SUBJECT = f"{CHILD_START}'s watch: the Sheet is fine again"
ALL_CLEAR_HTML = ('<div style="font-family:Arial,sans-serif;font-size:14px;color:#222">'
                  "<p>All clear. The Sheet has no problems and the watch gets it at its next sync.</p></div>")


class SheetFetchError(Exception):
    """The Sheet could not be read. `permanent` means a person has to fix something."""

    def __init__(self, reason: str, permanent: bool = False) -> None:
        super().__init__(reason)
        self.reason = reason
        self.permanent = permanent


class Fetcher(Protocol):
    def fetch(self) -> Tabs: ...


class FixtureFetcher:
    """SHEET_FIXTURE=path: the Sheet comes from a JSON file (local runs and tests)."""

    def __init__(self, path: str) -> None:
        self.path = Path(path)

    def fetch(self) -> Tabs:
        try:
            data = json.loads(self.path.read_text(encoding="utf-8"))
        except (OSError, ValueError) as e:
            raise SheetFetchError(f"The fixture file could not be read: {type(e).__name__}", permanent=True) from e
        if not isinstance(data, dict):
            raise SheetFetchError("The fixture file is not a JSON object of tabs", permanent=True)
        return data


class Mailer(Protocol):
    def enqueue(self, subject: str, html: str) -> int: ...


@dataclass(frozen=True)
class SheetState:
    cfg: dict[str, Any]
    tz_name: str
    problems: list[Problem]  # of the latest read, not of the version being served
    source: str  # "sheet", "last good" or "defaults"
    error: str  # the last fetch error, "" if none
    day: date
    at: int

    @property
    def tz(self) -> ZoneInfo:
        return ZoneInfo(self.tz_name)


class WeekCalendar(Protocol):
    """Timed events of the next seven days as timetable rows (familycal.py)."""

    def rows(self, today: date, tz: ZoneInfo, fetch: bool = True) -> list[list[Any]]: ...


class SheetService:
    CACHE_SECONDS = 60

    def __init__(self, db: DB, fetcher: Fetcher | None, mailer: Mailer, fallback_tz: str,
                 clock: Callable[[], int], calendar: WeekCalendar | None = None) -> None:
        self.db = db
        self.calendar = calendar
        self.fetcher = fetcher
        self.mailer = mailer
        self.fallback_tz = fallback_tz
        self.clock = clock
        self._lock = threading.Lock()
        self._state: SheetState | None = None
        self._fetched_at = -10**9
        if fetcher is None:
            log.info("sheet: not configured, serving the last good version or the built-in rows")

    def _today(self, tz_name: str, now: int) -> date:
        return datetime.fromtimestamp(now, ZoneInfo(tz_name)).date()

    def current(self, fetch: bool = True, force: bool = False) -> SheetState:
        """The config to serve. Reads the Sheet when `fetch` and the cache is over 60 s old."""
        now = self.clock()
        with self._lock:
            state = self._state
            fresh = now - self._fetched_at < self.CACHE_SECONDS
            if state and not force and (fresh or not fetch) and state.day == self._today(state.tz_name, now):
                return state
            if self.fetcher is not None and (force or (fetch and not fresh)):
                self._read(now)
                self._fetched_at = now
            self._state = self._serve(now, fetch or force)
            return self._state

    def _read(self, now: int) -> None:
        assert self.fetcher is not None
        try:
            tabs = self.fetcher.fetch()
        except SheetFetchError as e:
            log.warning("sheet: read failed: %s", e.reason)
            self.db.put("sheet.error", e.reason)
            if e.permanent:
                self._report([Problem("(the whole Sheet)", 0, [], e.reason, True)])
            return
        except Exception as e:  # never let a Sheet hiccup break a sync
            log.warning("sheet: read failed: %s", type(e).__name__)
            self.db.put("sheet.error", type(e).__name__)
            return
        if self.db.get("sheet.error"):
            self.db.put("sheet.error", "")
        tz_name = read_time_zone(tabs) or self.fallback_tz
        today = self._today(tz_name, now)
        built = build_config(tabs, today)
        bonus, bonus_problems = read_bonus(tabs, today)
        self._give(bonus, now)
        if built.cfg is not None:
            text = json.dumps(tabs, ensure_ascii=False)
            if text != self.db.get("sheet.good"):
                self.db.put("sheet.good", text)
        else:
            log.warning("sheet: new version rejected, %d problem(s); keeping the last good one",
                        len(built.problems))
        self._report(built.problems + bonus_problems)

    def _give(self, rows: list[tuple[date, int, str]], now: int) -> None:
        """Numbers what is new in the Bonus tab, for the watch to collect once.

        Rows have no identity, so each day's total is compared with what that
        day was already given: fixing a typo or sorting the rows gives nothing
        twice, raising a number gives the difference. Nothing is taken back.
        A free treat (0 peanuts) is known by its words: once a day each.
        """
        with self.db.tx():
            for day in sorted({r[0] for r in rows}):
                row = self.db.one("SELECT COALESCE(SUM(n), 0) AS n FROM bonus WHERE day=?", (day.isoformat(),))
                given = int(row["n"]) if row else 0
                for _, n, why in (r for r in rows if r[0] == day):
                    if n == 0:
                        if not self.db.one("SELECT 1 FROM bonus WHERE day=? AND n=0 AND why=?", (day.isoformat(), why)):
                            self.db.execute("INSERT INTO bonus (day, n, why, t) VALUES (?, 0, ?, ?)",
                                            (day.isoformat(), why, now))
                            log.info("bonus: a free treat for %s", day.isoformat())
                        continue
                    new = n - given
                    given = max(0, -new)
                    if new > 0:
                        self.db.execute("INSERT INTO bonus (day, n, why, t) VALUES (?, ?, ?, ?)",
                                        (day.isoformat(), new, why, now))
                        log.info("bonus: %d peanut(s) for %s", new, day.isoformat())

    def _report(self, problems: list[Problem]) -> None:
        """Email a problem set once; again when it changes; "all clear" when it empties."""
        new, old = problems_hash(problems), self.db.get("sheet.problem_hash", "")
        if new == old:
            return
        self.db.put("sheet.problems", json.dumps([asdict(p) for p in problems], ensure_ascii=False))
        self.db.put("sheet.problem_hash", new)
        if problems:
            self.mailer.enqueue(*problems_email(problems))
        else:
            self.mailer.enqueue(ALL_CLEAR_SUBJECT, ALL_CLEAR_HTML)

    def _with_calendar(self, cfg: dict[str, Any], day: date, tz_name: str, fetch: bool) -> None:
        """Adds the family calendar's week to the timetable. A calendar that
        cannot be read adds nothing: the Sheet's rows are served as they are."""
        if self.calendar is None:
            return
        try:
            extra = self.calendar.rows(day, ZoneInfo(tz_name), fetch)
        except Exception as e:  # never let the calendar break a sync
            log.warning("calendar: left out, %s", type(e).__name__)
            return
        if extra:
            from .familycal import merge
            cfg["tt"] = merge(cfg["tt"], extra, MAX_TIMETABLE)
            cfg["rev"] = config_rev(cfg)

    def _serve(self, now: int, fetch: bool = False) -> SheetState:
        stored = self.db.get("sheet.good")
        candidates: list[tuple[str, Tabs]] = []
        if stored:
            candidates.append(("sheet" if self.fetcher is not None else "last good", json.loads(stored)))
        candidates.append(("defaults", default_tabs()))
        problems = [Problem(**p) for p in json.loads(self.db.get("sheet.problems", "[]") or "[]")]
        error = self.db.get("sheet.error", "") or ""
        for source, tabs in candidates:
            tz_name = read_time_zone(tabs) or self.fallback_tz
            day = self._today(tz_name, now)
            built = build_config(tabs, day)
            if built.cfg is None:
                continue
            if source == "sheet" and (error or any(p.fatal for p in problems)):
                source = "last good"
            self._with_calendar(built.cfg, day, tz_name, fetch)
            self._remember_names(built.cfg, now)
            return SheetState(built.cfg, tz_name, problems, source, error, day, now)
        raise RuntimeError("the built-in rows do not validate")

    def _remember_names(self, cfg: dict[str, Any], now: int) -> None:
        """Keep id -> name so old events can still be named after a row is renamed."""
        if self.db.get("sheet.names_rev") == cfg["rev"]:
            return
        with self.db.tx():
            for kind in ("act", "rew", "egg"):
                for item in cfg.get(kind, []):
                    self.db.execute(
                        "INSERT INTO name (kind, id, n, seen) VALUES (?, ?, ?, ?) "
                        "ON CONFLICT(kind, id) DO UPDATE SET n=excluded.n, seen=excluded.seen",
                        (kind, item["id"], item["n"], now))
            self.db.put("sheet.names_rev", cfg["rev"])


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Check a Sheet fixture offline.")
    parser.add_argument("--check", metavar="FIXTURE", required=True, help="JSON file: {tab name: rows}")
    parser.add_argument("--date", help="today's date, YYYY-MM-DD (default: today)")
    args = parser.parse_args(argv)
    tabs = json.loads(Path(args.check).read_text(encoding="utf-8"))
    today = date.fromisoformat(args.date) if args.date else date.today()
    built = build_config(tabs, today)
    for p in built.problems:
        where = f"row {p.row}" if p.row else "whole tab"
        print(f"{'REJECTED' if p.fatal else 'left out'}: {p.tab} {where}: {p.reason}  [{' | '.join(p.cells)}]")
    if built.cfg is None:
        print("The Sheet is rejected. The server would keep the last good version.")
        return 1
    print(dumps(built.cfg))
    return 0


if __name__ == "__main__":
    sys.exit(main())
