"""The watch's event log: idempotent storage and what the day's events mean."""

from __future__ import annotations

import json
from dataclasses import dataclass
from datetime import date
from typing import Any
from zoneinfo import ZoneInfo

from .db import DB
from .util import day_bounds

URGENT = ("tkt", "dl", "egg")
MIN_VALID_T = 1_600_000_000  # before this the watch clock was never set


@dataclass(frozen=True)
class Event:
    seq: int
    t: int
    kind: str
    a: int
    b: int
    c: Any
    ts: int  # the time to file it under: `t`, or the receive time when `t` is unusable


def _int(value: Any) -> int:
    if isinstance(value, bool):
        return int(value)
    if isinstance(value, (int, float)):
        return int(value)
    return 0


def _parse(seq: int, raw: Any, rx: int) -> Event:
    """One `[t, kind, a, b, c]`. Missing trailing numbers are 0. Odd input is kept, not refused."""
    if not isinstance(raw, list) or len(raw) < 2 or not isinstance(raw[1], str):
        return Event(seq, 0, "?", 0, 0, raw, rx)
    t = _int(raw[0])
    a = _int(raw[2]) if len(raw) > 2 else 0
    b = _int(raw[3]) if len(raw) > 3 else 0
    c = raw[4] if len(raw) > 4 else 0
    ts = t if MIN_VALID_T < t <= rx + 86400 else rx
    return Event(seq, t, raw[1][:16], a, b, c, ts)


def store_events(db: DB, dev: str, seq: int, raw_events: list[Any], rx: int) -> tuple[int, list[Event]]:
    """Store events numbered seq, seq+1, ... once each.

    Returns (ack, the events that were new). `ack` is the first event number
    the server has not stored, and at least seq + len(raw_events).

    A repeat of a stored number with the same content is ignored. The same
    number with different content means the watch's log was erased and its
    numbering started over; the server then opens a new numbering epoch and
    stores it, so no event is lost.
    """
    new: list[Event] = []
    with db.tx():
        row = db.one("SELECT epoch FROM device WHERE dev=?", (dev,))
        if row is None:
            db.execute("INSERT INTO device (dev) VALUES (?)", (dev,))
            epoch = 0
        else:
            epoch = int(row["epoch"])
        for offset, raw in enumerate(raw_events):
            event = _parse(seq + offset, raw, rx)
            c_json = json.dumps(event.c, separators=(",", ":"), ensure_ascii=False)
            old = db.one("SELECT t, kind, a, b, c FROM event WHERE dev=? AND epoch=? AND seq=?",
                         (dev, epoch, event.seq))
            if old is not None:
                same = (event.t, event.kind, event.a, event.b, c_json)
                if (old["t"], old["kind"], old["a"], old["b"], old["c"]) == same:
                    continue
                epoch += 1
                db.execute("UPDATE device SET epoch=? WHERE dev=?", (epoch, dev))
            db.execute(
                "INSERT INTO event (dev, epoch, seq, t, kind, a, b, c, rx, ts) VALUES (?,?,?,?,?,?,?,?,?,?)",
                (dev, epoch, event.seq, event.t, event.kind, event.a, event.b, c_json, rx, event.ts))
            new.append(event)
        top = db.one("SELECT MAX(seq) AS m FROM event WHERE dev=? AND epoch=?", (dev, epoch))
        stored_next = (int(top["m"]) + 1) if top and top["m"] is not None else 0
    return max(seq + len(raw_events), stored_next), new


def events_between(db: DB, start: int, end: int, kinds: tuple[str, ...] | None = None) -> list[Event]:
    sql = "SELECT seq, t, kind, a, b, c, ts FROM event WHERE ts>=? AND ts<?"
    params: list[Any] = [start, end]
    if kinds:
        sql += f" AND kind IN ({','.join('?' * len(kinds))})"
        params += list(kinds)
    rows = db.query(sql + " ORDER BY ts, epoch, seq", params)
    return [Event(r["seq"], r["t"], r["kind"], r["a"], r["b"], json.loads(r["c"]), r["ts"]) for r in rows]


def done_ids(events: list[Event]) -> set[int]:
    """Activities finished and not taken back, from one day's events in time order."""
    done: set[int] = set()
    for e in events:
        if e.kind == "done":
            done.add(e.a)
        elif e.kind == "undo":
            done.discard(e.a)
    return done


def must_dos(cfg: dict[str, Any], day: date) -> list[dict[str, Any]]:
    """The Must do activities that show on a day (respecting Days)."""
    bit = 1 << day.weekday()
    return [a for a in cfg["act"] if a["g"] == 0 and a["d"] & bit]


def open_must_dos(db: DB, cfg: dict[str, Any], tz: ZoneInfo, day: date) -> list[str]:
    """Names of the day's must-dos with no `done` on record (after `undo`)."""
    start, end = day_bounds(day, tz)
    done = done_ids(events_between(db, start, end, ("done", "undo")))
    return [a["n"] for a in must_dos(cfg, day) if a["id"] not in done]


def lookup_name(db: DB, cfg: dict[str, Any], kind: str, ident: int) -> str | None:
    """An activity's ("act") or ticket's ("rew") or egg treat's ("egg") name by id, also after it left the Sheet."""
    for item in cfg.get(kind, []):
        if item["id"] == ident:
            return str(item["n"])
    row = db.one("SELECT n FROM name WHERE kind=? AND id=?", (kind, ident))
    return str(row["n"]) if row else None
