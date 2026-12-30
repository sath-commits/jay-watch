"""The once-a-minute jobs. Each one is safe to run again and keeps its own "done" mark."""

from __future__ import annotations

import asyncio
import logging
from pathlib import Path

from starlette.concurrency import run_in_threadpool

from . import notify, summary
from .context import Ctx

log = logging.getLogger("scheduler")

TICK_SECONDS = 60
KEEP_AUDIO_SECONDS = 7 * 86400  # her voice messages, after they were sent
KEEP_MESSAGE_SECONDS = 30 * 86400  # the parents' voice notes, once the watch holds them


def cleanup(ctx: Ctx) -> None:
    """Hourly: delete audio that has done its job."""
    now = ctx.clock()
    if now - int(ctx.db.get("cleanup_at", "0") or 0) < 3600:
        return
    ctx.db.put("cleanup_at", str(now))
    rows = ctx.db.query(
        "SELECT id, path FROM outbox WHERE kind='audio' AND path<>'' AND state IN ('sent','failed','expired','emailed') "
        "AND created_at<?", (now - KEEP_AUDIO_SECONDS,))
    for row in rows:
        ogg = Path(row["path"])
        ogg.unlink(missing_ok=True)
        ogg.with_suffix(".wav").unlink(missing_ok=True)
        ogg.with_suffix(".mp3").unlink(missing_ok=True)
        ctx.db.execute("UPDATE outbox SET path='' WHERE id=?", (row["id"],))
    held = ctx.db.one("SELECT MAX(msg) AS m FROM device")
    for row in ctx.db.query("SELECT id, path FROM message WHERE path<>'' AND t<? AND id<=?",
                            (now - KEEP_MESSAGE_SECONDS, int(held["m"] or 0) if held else 0)):
        Path(row["path"]).unlink(missing_ok=True)
        ctx.db.execute("UPDATE message SET path='' WHERE id=?", (row["id"],))
    ctx.db.execute("DELETE FROM wa_seen WHERE t<?", (now - 30 * 86400,))


def tick(ctx: Ctx) -> None:
    for name, job in (
        ("deadline fallback", lambda: notify.deadline_fallback(ctx)),
        ("weekly summary", lambda: summary.send_if_due(ctx)),
        ("whatsapp retry", ctx.wa.flush_due),
        ("email instead", lambda: notify.email_unsent(ctx)),
        ("email", ctx.mailer.flush),
        ("cleanup", lambda: cleanup(ctx)),
    ):
        try:
            job()
        except Exception:
            log.exception("scheduler: %s failed", name)


async def run(ctx: Ctx) -> None:
    while True:
        await asyncio.sleep(TICK_SECONDS)
        await run_in_threadpool(tick, ctx)
