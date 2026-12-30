"""POST /v1/sync: the one call the watch makes every hour (docs/protocol.md)."""

from __future__ import annotations

import logging
from typing import Any

from .config import BOARD_ID
from .context import Ctx
from .events import URGENT, Event, store_events
from .sheet import snake_minutes
from .util import local, next_transition, utc_offset

log = logging.getLogger("sync")

MAX_MESSAGES = 5
MAX_EVENTS = 5000
MAX_BONUSES = 5
MAX_GAME_MIN = 240  # one free row
BONUS_KEEP_S = 30 * 86400  # a watch that lost its memory is not given years of them


class BadRequest(Exception):
    pass


def _int(value: Any, default: int = 0) -> int:
    return int(value) if isinstance(value, (int, float)) and not isinstance(value, bool) else default


def _str(value: Any) -> str:
    return value[:64] if isinstance(value, str) else ""


def handle_sync(ctx: Ctx, body: Any) -> tuple[dict[str, Any], list[Event]]:
    """Returns the response and the new urgent events (to message the parents about)."""
    if not isinstance(body, dict) or _int(body.get("v")) != 1:
        raise BadRequest("v must be 1")
    dev = body.get("dev")
    if not isinstance(dev, str) or not dev or len(dev) > 32:
        raise BadRequest("dev is missing")
    events = body.get("ev", [])
    if not isinstance(events, list) or len(events) > MAX_EVENTS:
        raise BadRequest("ev must be a list")
    fw = _str(body.get("fw"))
    held_cfg = _str(body.get("cfg"))
    held_words = _str(body.get("words"))
    held_msg = _int(body.get("msg"))
    raw_bat = body.get("bat")
    readings = [_int(x) for x in raw_bat[:3]] if isinstance(raw_bat, list) else []
    bat = readings + [0] * (3 - len(readings))

    now = ctx.clock()
    state = ctx.sheet.current()
    tz = state.tz

    ack, new = store_events(ctx.db, dev, _int(body.get("seq")), events, now)
    ctx.db.execute(
        "UPDATE device SET last_sync_at=?, fw=?, bat_mv=?, bat_pct=?, bat_state=?, cfg_rev=?, watch_t=?, msg=? "
        "WHERE dev=?", (now, fw, bat[0], bat[1], bat[2], held_cfg, _int(body.get("t")), held_msg, dev))

    out: dict[str, Any] = {"now": now, "off": utc_offset(tz, now)}
    change = next_transition(tz, now)
    if change:
        out["dst"] = [change[0], change[1]]
    out["ack"] = ack
    if state.cfg["rev"] != held_cfg:
        out["cfg"] = state.cfg
    today = local(now, tz).date()
    if held_words != today.isoformat():
        try:
            out["words"] = ctx.words.for_day(today)
        except Exception:
            log.exception("sync: today's words could not be made")
    out["msgs"] = _messages(ctx, held_msg)
    if "bon" in body:  # builds before the Bonus tab do not ask
        bonuses = _bonuses(ctx, _int(body.get("bon")), now)
        if bonuses:
            out["bon"] = bonuses
    if _int(body.get("ota")) == 1 and dev == BOARD_ID:
        build = ctx.fw.offer(fw)
        if build:
            out["ota"] = {"ver": build.ver, "n": build.n, "sha": build.sha}
    log.info("sync: %s fw %s, %d event(s) (%d new), ack %d, bat %d%%%s%s%s", dev, fw or "?", len(events),
             len(new), ack, bat[1], ", cfg" if "cfg" in out else "", ", words" if "words" in out else "",
             ", ota" if "ota" in out else "")
    power = body.get("pw")
    if isinstance(power, str) and power:  # how the watch spent its time on battery: read from the log when hunting drain
        log.info("power: %s %s", dev, power[:200].encode("ascii", "replace").decode().replace("\n", " ").replace("\r", " "))
    return out, [e for e in new if e.kind in URGENT]


def _bonuses(ctx: Ctx, held: int, now: int) -> list[list[Any]]:
    """[number, peanuts, what she did] above the watch's highest number, oldest first.

    A free treat for the games ("30 more minutes of games") has the minutes as a fourth.
    """
    _number_above(ctx, "bonus", held)
    rows = ctx.db.query("SELECT seq, n, why FROM bonus WHERE seq>? AND t>? ORDER BY seq LIMIT ?",
                        (held, now - BONUS_KEEP_S, MAX_BONUSES))
    out = []
    for r in rows:
        minutes = min(snake_minutes(r["why"]), MAX_GAME_MIN) if r["n"] == 0 else 0
        out.append([r["seq"], r["n"], r["why"]] + ([minutes] if minutes else []))
    return out


def _number_above(ctx: Ctx, table: str, held: int) -> None:
    top = ctx.db.one("SELECT seq FROM sqlite_sequence WHERE name=?", (table,))
    if held > (int(top["seq"]) if top else 0):
        # The watch holds a higher id than this database ever gave out (the
        # database was replaced). Number new rows above it so none is skipped.
        with ctx.db.tx():
            if top:
                ctx.db.execute("UPDATE sqlite_sequence SET seq=? WHERE name=?", (held, table))
            else:
                ctx.db.execute("INSERT INTO sqlite_sequence (name, seq) VALUES (?, ?)", (table, held))


def _messages(ctx: Ctx, held: int) -> list[dict[str, int]]:
    """Voice messages above the watch's highest id, oldest first, at most 5."""
    _number_above(ctx, "message", held)
    rows = ctx.db.query(
        "SELECT id, parent, t, s, n FROM message WHERE id>? AND path<>'' ORDER BY id LIMIT ?",
        (held, MAX_MESSAGES))
    return [{"id": r["id"], "from": r["parent"], "t": r["t"], "s": r["s"], "n": r["n"]} for r in rows]
