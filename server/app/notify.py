"""What the parents are told on WhatsApp: tickets, the must-do deadline, her voice messages."""

from __future__ import annotations

import logging
from html import escape
from pathlib import Path

from . import audio
from .config import CHILD, CHILD_START, PARENT_NAMES
from .context import Ctx
from .events import Event, events_between, lookup_name, must_dos, open_must_dos
from .mailer import TO_PARENT2, TO_PARENT1, TO_BOTH
from .util import at_minutes, day_bounds, fmt_minutes, fmt_when, join_names, local
from .whatsapp import TEXT_HER_VOICE_FAILED

log = logging.getLogger("notify")

LATE_SECONDS = 30 * 60  # an event older than this is told with its time
FALLBACK_AFTER_MINUTES = 10
EMAIL_AFTER_SECONDS = 10 * 60  # a message WhatsApp has not taken by then goes out by email
EMAIL_CLOSED_SECONDS = 30  # the same when the parent has not written for a day, so WhatsApp cannot take it


def ticket_text(ctx: Ctx, event: Event) -> str:
    state = ctx.sheet.current(fetch=False)
    name = lookup_name(ctx.db, state.cfg, "rew", event.a)
    peanuts = f"{event.b} peanut{'s' if event.b != 1 else ''}"
    what = f'"{name}"' if name else "a prize that is no longer in the Sheet"
    text = f"{CHILD_START} bought a prize: {what} for {peanuts}. It is on the watch, ready to show you."
    if ctx.clock() - event.ts > LATE_SECONDS:
        text += f" (Bought {fmt_when(event.ts, state.tz, local(ctx.clock(), state.tz).date())}.)"
    return text


def egg_text(ctx: Ctx, event: Event) -> str | None:
    """None for an egg with no treat for the parents to hand over."""
    if not isinstance(event.c, int) or event.c <= 0:
        return None
    state = ctx.sheet.current(fetch=False)
    name = lookup_name(ctx.db, state.cfg, "egg", event.c)
    what = f'"{name}"' if name else "a treat that is no longer in the Sheet"
    return f"{CHILD_START} finished the week and Jay's egg hatched. The treat inside: {what}."


def deadline_text(ctx: Ctx, event: Event) -> str:
    state = ctx.sheet.current(fetch=False)
    ids = [i for i in event.c if isinstance(i, int)] if isinstance(event.c, list) else []
    names = [lookup_name(ctx.db, state.cfg, "act", i) or "an item that is no longer in the Sheet" for i in ids]
    deadline = state.cfg["set"]["dl"]
    when = f" ({fmt_minutes(deadline)})" if deadline >= 0 else ""
    if names:
        text = f"The must-do deadline{when} has passed. Still open: {join_names(names)}."
    else:
        count = max(event.a, 0)
        text = f"The must-do deadline{when} has passed with {count} must-do{'s' if count != 1 else ''} still open."
    if ctx.clock() - event.ts > LATE_SECONDS:
        text += f" (As of {fmt_when(event.ts, state.tz, local(ctx.clock(), state.tz).date())}.)"
    return text


def urgent(ctx: Ctx, events: list[Event]) -> None:
    """Background task after a sync that stored `tkt`, `dl` or `egg` events."""
    for event in events:
        try:
            if event.kind == "egg":
                told = egg_text(ctx, event)
                if told is None:
                    continue
                text = told
            else:
                text = ticket_text(ctx, event) if event.kind == "tkt" else deadline_text(ctx, event)
            for parent in PARENT_NAMES:
                ctx.wa.enqueue_text(parent, text)
        except Exception:
            log.exception("notify: could not word a %s event", event.kind)
    ctx.wa.flush_all()


def deadline_fallback(ctx: Ctx) -> bool:
    """Once a minute: tell the parents if the deadline passed while the watch was out of reach.

    Fires once per day when the must-do deadline passed 10 minutes ago, the
    watch has not synced since the deadline, and neither a `dl` event nor an
    all-done state is known for today.
    """
    state = ctx.sheet.current(fetch=False)
    deadline = state.cfg["set"]["dl"]
    if deadline < 0:
        return False
    now = ctx.clock()
    tz = state.tz
    today = local(now, tz).date()
    deadline_at = at_minutes(today, deadline, tz)
    if now < deadline_at + FALLBACK_AFTER_MINUTES * 60:
        return False
    key = f"deadline_fallback:{today.isoformat()}"
    if ctx.db.get(key):
        return False
    row = ctx.db.one("SELECT MAX(last_sync_at) AS at FROM device")
    last_sync = row["at"] if row else None
    if last_sync is None:
        return False  # no watch has ever synced: nothing is known
    if int(last_sync) >= deadline_at:
        ctx.db.put(key, "synced")  # the watch was in reach; its own `dl` event speaks for it
        return False
    start, end = day_bounds(today, tz)
    if events_between(ctx.db, start, end, ("dl",)):
        ctx.db.put(key, "dl")
        return False
    if not must_dos(state.cfg, today):
        ctx.db.put(key, "none")
        return False
    still_open = open_must_dos(ctx.db, state.cfg, tz, today)
    if not still_open:
        ctx.db.put(key, "all done")
        return False
    ctx.db.put(key, "sent")
    ctx.wa.tell_parents(f"The watch hasn't checked in since {fmt_when(int(last_sync), tz, today)}. "
                        f"Still open then: {join_names(still_open)}.")
    return True


def voice_from_watch(ctx: Ctx, voice_id: int) -> None:
    """Background task after POST /v1/voice: WAV -> Ogg/Opus -> the parent's WhatsApp."""
    row = ctx.db.one("SELECT parent, path FROM voice WHERE id=?", (voice_id,))
    if row is None:
        return
    parent = int(row["parent"])
    wav = Path(row["path"])
    ogg = wav.with_suffix(".ogg")
    try:
        audio.to_ogg_opus(wav, ogg)
    except audio.AudioError as e:
        log.error("notify: voice message %d not converted: %s", voice_id, e)
        ctx.db.execute("UPDATE voice SET state='failed' WHERE id=?", (voice_id,))
        ctx.wa.enqueue_text(parent, TEXT_HER_VOICE_FAILED)
        ctx.wa.flush(parent)
        return
    ctx.db.execute("UPDATE voice SET state='queued' WHERE id=?", (voice_id,))
    ctx.wa.enqueue_audio(parent, ogg)
    ctx.wa.flush(parent)


def email_unsent(ctx: Ctx) -> int:
    """Once a minute: email what WhatsApp would not deliver. Returns how many emails were queued.

    Alerts share one email, each told once although it was meant for both
    parents. Each of her voice messages is an email with an MP3,
    only to the parent she recorded it for.
    """
    if not ctx.mailer.enabled:
        return 0
    state = ctx.sheet.current(fetch=False)
    today = local(ctx.clock(), state.tz).date()
    alerts: dict[str, str] = {}
    count = 0
    for row in ctx.wa.take_unsent(EMAIL_AFTER_SECONDS, EMAIL_CLOSED_SECONDS):
        when = fmt_when(int(row["created_at"]), state.tz, today)
        if row["kind"] != "audio":
            told = ctx.db.one("SELECT 1 FROM outbox WHERE kind='text' AND state='emailed' AND body=? AND id<? "
                              "AND created_at>?", (row["body"], row["id"], int(row["created_at"]) - 3600))
            if told is None:
                alerts.setdefault(row["body"], when)
            continue
        source = Path(row["path"]) if row["path"] else None
        if source is None or not source.is_file():
            log.warning("notify: voice message in outbox row %d is no longer stored", row["id"])
            continue
        attach = source.with_suffix(".mp3")
        try:
            audio.to_mp3(source, attach)
        except audio.AudioError as e:
            log.error("notify: outbox row %d not made into an MP3: %s", row["id"], e)
            attach = source
        parent = PARENT_NAMES.get(row["parent"], "you")
        ctx.mailer.enqueue(f"{CHILD_START} sent {parent} a voice message",
                           f"<p>{escape(CHILD_START)} recorded this voice message for {escape(parent)} on the watch, {escape(when)}. "
                           f"The recording is attached as an MP3.</p>"
                           + ("<p>To answer, send a voice note to the watch's WhatsApp number.</p>"
                              if ctx.settings.wa_enabled else ""), attach, TO_PARENT2 if row["parent"] == 2 else TO_PARENT1)
        count += 1
    if alerts:
        items = "".join(f"<li>{escape(text)} <small>({escape(when)})</small></li>" for text, when in alerts.items())
        subject = next(iter(alerts)) if len(alerts) == 1 else f"{len(alerts)} alerts from {CHILD}'s watch"
        ctx.mailer.enqueue(subject[:120], f"<ul>{items}</ul>", who=TO_BOTH)
        count += 1
    return count
