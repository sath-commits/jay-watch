"""The weekly summary: Monday to Sunday, emailed on Sunday at 18:00 local time."""

from __future__ import annotations

import html
from collections import defaultdict
from datetime import date, timedelta
from typing import Any

from .config import CHILD_START
from .context import Ctx
from .events import Event, done_ids, events_between, lookup_name, must_dos
from .util import DOW, day_bounds, fmt_clock, fmt_minutes, local

SEND_WEEKDAY = 6  # Sunday
SEND_MINUTES = 18 * 60
LOW_BATTERY = 15
BURST_TICKS = 3  # this many ticks within BURST_SECONDS is "ticked within one minute"
BURST_SECONDS = 60
UNDO_SPIKE = 3


def week_start(day: date) -> date:
    return day - timedelta(days=day.weekday())


def _in_range(minutes: int, span: list[int]) -> bool:
    """Is a time of day inside [start, end)? The span may cross midnight."""
    start, end = span
    if start < 0 or end < 0:
        return False
    return start <= minutes < end if start < end else (minutes >= start or minutes < end)


def build_summary(ctx: Ctx, any_day: date | None = None) -> dict[str, Any]:
    """The week's facts as plain data. `any_day` picks the week (default: this week)."""
    state = ctx.sheet.current(fetch=False)
    cfg, tz = state.cfg, state.tz
    now = ctx.clock()
    today = local(now, tz).date()
    monday = week_start(any_day or today)
    settings = cfg["set"]

    def act_name(ident: int) -> str:
        return lookup_name(ctx.db, cfg, "act", ident) or f"activity {ident}"

    days: list[dict[str, Any]] = []
    odd: list[str] = []
    done_days: dict[int, int] = defaultdict(int)  # activity id -> days it was done
    tickets: list[dict[str, Any]] = []
    nights: list[dict[str, Any]] = []
    low_readings: list[dict[str, Any]] = []
    failed_syncs: list[int] = []
    week_events: list[Event] = []
    chore_days = 0

    for offset in range(7):
        day = monday + timedelta(days=offset)
        label = DOW[day.weekday()]
        start, end = day_bounds(day, tz)
        events = events_between(ctx.db, start, end) if day <= today else []
        week_events += events
        finished = done_ids(events)
        for ident in finished:
            done_days[ident] += 1
        read_ids = {e.a for e in events if e.kind == "read"}
        for ident in read_ids - finished:
            done_days[ident] += 1
        must = must_dos(cfg, day)
        must_open = [a["n"] for a in must if a["id"] not in finished]
        chore_day = day <= today and not must_open
        chore_days += chore_day
        dones = [e for e in events if e.kind == "done"]
        ticks = [e for e in dones if e.c != 1]
        undos = sum(1 for e in events if e.kind == "undo")
        steps = sum(e.a for e in events if e.kind == "stp")
        battery = [e for e in events if e.kind == "bat"]
        days.append({
            "date": day.isoformat(), "dow": label, "future": day > today,
            "done": [act_name(i) for i in sorted(finished, key=lambda i: act_name(i).lower())],
            "must_done": len(must) - len(must_open), "must_of": len(must), "must_open": must_open,
            "chore_day": bool(chore_day),
            "reading_min": sum(e.b for e in events if e.kind == "read"),
            "steps": steps, "active_min": sum(e.b for e in events if e.kind == "stp"),
            "battery_low": min((e.b for e in battery), default=None),
            "undos": undos, "events": len(events),
        })

        for e in events:
            if e.kind == "tkt":
                tickets.append({"when": f"{label} {fmt_clock(e.ts, tz)}", "peanuts": e.b,
                                "ticket": lookup_name(ctx.db, cfg, "rew", e.a) or f"ticket {e.a}"})
            elif e.kind == "slp" and e.b > e.a > 0:
                nights.append({"woke": label, "from": fmt_clock(e.a, tz), "to": fmt_clock(e.b, tz),
                               "hours": round((e.b - e.a) / 3600, 1)})
            elif e.kind == "sys" and e.a == 4 and e.b > 0:
                failed_syncs.append(e.b)
            elif e.kind == "sys" and e.a == 3:
                odd.append(f"{label}: an update was rolled back at {fmt_clock(e.ts, tz)}.")

        below = False
        for e in battery:  # one line per dip under 15%, not one per reading
            if e.b < LOW_BATTERY and not below:
                low_readings.append({"when": f"{label} {fmt_clock(e.ts, tz)}", "pct": e.b})
            elif e.b < LOW_BATTERY and low_readings and e.b < low_readings[-1]["pct"]:
                low_readings[-1]["pct"] = e.b
            below = e.b < LOW_BATTERY

        # Anything odd about the day.
        if len(ticks) >= 2 and ticks[-1].ts - ticks[0].ts <= BURST_SECONDS:
            odd.append(f"{label}: every item ticked that day ({len(ticks)}) was ticked within one minute, at "
                       f"{fmt_clock(ticks[0].ts, tz)}: {', '.join(act_name(t.a) for t in ticks)}.")
        else:
            for i in range(len(ticks) - BURST_TICKS + 1):
                burst = [t for t in ticks[i:] if t.ts - ticks[i].ts <= BURST_SECONDS]
                if len(burst) >= BURST_TICKS:
                    odd.append(f"{label}: {len(burst)} items ticked within one minute at "
                               f"{fmt_clock(ticks[i].ts, tz)}: {', '.join(act_name(t.a) for t in burst)}.")
                    break
        for e in dones:
            at = local(e.ts, tz)
            minutes = at.hour * 60 + at.minute
            how = "finished by timer" if e.c == 1 else "ticked"
            if settings["qsd"] & (1 << day.weekday()) and _in_range(minutes, settings["qs"]):
                odd.append(f"{label}: {act_name(e.a)} {how} at {fmt_minutes(minutes)}, during school quiet hours.")
            elif _in_range(minutes, settings["qb"]):
                odd.append(f"{label}: {act_name(e.a)} {how} at {fmt_minutes(minutes)}, after bedtime.")
        if dones and steps == 0:
            odd.append(f"{label}: {len(dones)} item(s) done but zero steps counted.")
        if undos >= UNDO_SPIKE:
            odd.append(f"{label}: {undos} ticks were taken back.")
        if day < today and not events:
            odd.append(f"{label}: nothing arrived from the watch.")

    if failed_syncs:
        odd.append(f"Failed syncs: {sum(failed_syncs)} in all, {max(failed_syncs)} in a row at worst.")

    targets = [{"activity": a["n"], "target": a["wk"], "done": done_days.get(a["id"], 0),
                "met": done_days.get(a["id"], 0) >= a["wk"]} for a in cfg["act"] if a["wk"] > 0]
    needed = max(7 - settings["rest"], 0)
    quest = {
        "targets": targets, "chore_days": chore_days, "chore_days_needed": needed,
        "rest_days_allowed": settings["rest"], "chore_days_met": chore_days >= needed,
        "met": chore_days >= needed and all(t["met"] for t in targets),
        "egg_hatched": any(e.kind == "egg" for e in week_events),
    }
    sunday = monday + timedelta(days=6)
    return {
        "week": f"{monday.isoformat()} to {sunday.isoformat()}", "complete": today > sunday,
        "days": days, "quest": quest, "tickets": tickets,
        "reading_min": sum(d["reading_min"] for d in days), "sleep": nights,
        "battery_under_15": low_readings, "odd": odd,
    }


_TD = 'style="border:1px solid #ccc;padding:5px 8px;vertical-align:top"'
_TH = 'style="border:1px solid #ccc;padding:5px 8px;text-align:left;background:#f3f3f3"'


def _table(head: list[str], rows: list[list[Any]]) -> str:
    cells = "".join(f"<th {_TH}>{html.escape(h)}</th>" for h in head)
    body = "".join("<tr>" + "".join(f"<td {_TD}>{html.escape(str(c))}</td>" for c in row) + "</tr>" for row in rows)
    return f'<table style="border-collapse:collapse;margin:6px 0 14px">{"<tr>" + cells + "</tr>"}{body}</table>'


def _h2(text: str) -> str:
    return f'<h3 style="margin:16px 0 4px;font-size:15px">{html.escape(text)}</h3>'


def render_html(s: dict[str, Any]) -> str:
    """Plain, scannable HTML with inline styles and no external assets."""
    parts = ['<div style="font-family:Arial,sans-serif;font-size:14px;color:#222;max-width:760px">',
             f'<h2 style="font-size:18px;margin:0 0 4px">{html.escape(CHILD_START)}\'s week: {html.escape(s["week"])}</h2>']
    if not s["complete"]:
        parts.append('<p style="margin:0;color:#666">The week is not over yet: this is how it stands now.</p>')

    parts.append(_h2("Anything odd"))
    if s["odd"]:
        parts.append("<ul style=\"margin:4px 0 12px;padding-left:20px\">"
                     + "".join(f"<li>{html.escape(line)}</li>" for line in s["odd"]) + "</ul>")
    else:
        parts.append("<p style=\"margin:4px 0 12px\">Nothing odd this week.</p>")

    q = s["quest"]
    verdict = "Done" if q["met"] else "Not done"
    egg = " The egg hatched." if q["egg_hatched"] else ""
    parts.append(_h2(f"Weekly quest: {verdict}.{egg}"))
    rows = [[t["activity"], f'{t["done"]} of {t["target"]} days', "Yes" if t["met"] else "No"] for t in q["targets"]]
    rows.append(["Chore days (all must-dos done)",
                 f'{q["chore_days"]} of {q["chore_days_needed"]} needed ({q["rest_days_allowed"]} rest allowed)',
                 "Yes" if q["chore_days_met"] else "No"])
    parts.append(_table(["Target", "Result", "Met"], rows))

    parts.append(_h2("Each day"))
    rows = []
    for d in s["days"]:
        if d["future"]:
            rows.append([d["dow"], "-", "-", "-", "-", "-", "-"])
            continue
        must = f'{d["must_done"]} of {d["must_of"]}' if d["must_of"] else "none set"
        if d["must_open"]:
            must += " (open: " + ", ".join(d["must_open"]) + ")"
        battery = f'{d["battery_low"]}%' if d["battery_low"] is not None else "-"
        rows.append([d["dow"], ", ".join(d["done"]) or "-", must, d["reading_min"],
                     f'{d["steps"]} ({d["active_min"]} active min)', battery, d["undos"]])
    parts.append(_table(["Day", "Done", "Must-dos", "Reading min", "Steps", "Battery low", "Undos"], rows))

    parts.append(_h2("Tickets bought"))
    if s["tickets"]:
        parts.append(_table(["When", "Ticket", "Peanuts"],
                            [[t["when"], t["ticket"], t["peanuts"]] for t in s["tickets"]]))
    else:
        parts.append("<p style=\"margin:4px 0 12px\">None.</p>")

    parts.append(_h2(f'Reading: {s["reading_min"]} minutes this week'))

    parts.append(_h2("Sleep"))
    if s["sleep"]:
        parts.append(_table(["Woke on", "Asleep", "Awake", "Hours"],
                            [[n["woke"], n["from"], n["to"], n["hours"]] for n in s["sleep"]]))
    else:
        parts.append("<p style=\"margin:4px 0 12px\">No sleep was logged.</p>")

    parts.append(_h2("Battery under 15%"))
    if s["battery_under_15"]:
        parts.append(_table(["When", "Lowest"], [[b["when"], f'{b["pct"]}%'] for b in s["battery_under_15"]]))
    else:
        parts.append("<p style=\"margin:4px 0 12px\">Never.</p>")
    parts.append("</div>")
    return "".join(parts)


def subject(s: dict[str, Any]) -> str:
    return f"{CHILD_START}'s week: {s['week']}"


def send_if_due(ctx: Ctx) -> bool:
    """Once a minute: on Sunday from 18:00 local time, email this week's summary once."""
    state = ctx.sheet.current(fetch=False)
    at = local(ctx.clock(), state.tz)
    if at.weekday() != SEND_WEEKDAY or at.hour * 60 + at.minute < SEND_MINUTES:
        return False
    key = f"summary_sent:{week_start(at.date()).isoformat()}"
    if ctx.db.get(key):
        return False
    summary = build_summary(ctx)
    ctx.db.put(key, "1")
    ctx.mailer.enqueue(subject(summary), render_html(summary))
    return True
