"""The HTTP app: routes, auth, and the wiring of the modules."""

from __future__ import annotations

import asyncio
import contextlib
import hashlib
import hmac
import json
import logging
import re
import time
from datetime import date
from pathlib import Path
from typing import Any, AsyncIterator, Awaitable, Callable
from zoneinfo import ZoneInfo

import httpx
from fastapi import BackgroundTasks, FastAPI, Request
from fastapi.responses import FileResponse, HTMLResponse, PlainTextResponse, Response
from starlette.concurrency import run_in_threadpool

from . import audio, notify, scheduler, summary
from .config import BOARD_ID, PARENT_NAMES, Settings
from .context import Ctx
from .db import DB
from .events import events_between
from .familycal import CalendarService
from .firmware import MAX_IMAGE_BYTES, FirmwareError, FirmwareStore, version_key
from .google import GoogleSheetFetcher, LinkSheetFetcher
from .mailer import Mailer
from .privacy import PAGE as PRIVACY_PAGE
from .sheet import Fetcher, FixtureFetcher, SheetService
from .sync import BadRequest, handle_sync
from .util import dumps
from .whatsapp import WhatsApp
from .words import Words

log = logging.getLogger("app")

MAX_SYNC_BYTES = 1024 * 1024
MAX_VOICE_BYTES = 2_500_000  # 60 s of 16 kHz 16-bit PCM is 1.92 MB
MAX_WEBHOOK_BYTES = 1024 * 1024


class TooLarge(Exception):
    pass


def setup_logging() -> None:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    # httpx logs full URLs at INFO: media links and ids do not belong in logs.
    logging.getLogger("httpx").setLevel(logging.WARNING)
    logging.getLogger("httpcore").setLevel(logging.WARNING)


def build_context(settings: Settings, transport: httpx.BaseTransport | None = None,
                  clock: Callable[[], int] | None = None) -> Ctx:
    data_dir = settings.data_dir.resolve()
    data_dir.mkdir(parents=True, exist_ok=True)
    db = DB(data_dir / "watch.db")
    http = httpx.Client(transport=transport, follow_redirects=False)
    now = clock or (lambda: int(time.time()))
    mailer = Mailer(settings, db, http, now)
    fetcher: Fetcher | None = None
    if settings.sheet_fixture:
        fetcher = FixtureFetcher(settings.sheet_fixture)
    elif settings.sheet_id and settings.google_sa_json:
        fetcher = GoogleSheetFetcher(settings.sheet_id, settings.google_sa_json, http)
    elif settings.sheet_id:
        fetcher = LinkSheetFetcher(settings.sheet_id, settings.sheet_gids, http)
    calendar = CalendarService(db, http, settings.calendar_ics_url, now) if settings.calendar_enabled else None
    sheet = SheetService(db, fetcher, mailer, settings.tz_name, now, calendar)
    wa = WhatsApp(settings, db, http, now, data_dir / "msg",
                  tz=lambda: ZoneInfo(sheet.current(fetch=False).tz_name))
    ctx = Ctx(settings=settings, db=db, http=http, clock=now, mailer=mailer, sheet=sheet,
              words=Words(data_dir / "wordpic", settings.tamil_words), wa=wa, fw=FirmwareStore(db, data_dir / "fw", now))
    if not settings.watch_key or not settings.admin_key:
        log.warning("app: WATCH_KEY or ADMIN_KEY is not set, so those requests are all refused")
    if not mailer.enabled:
        log.info("email: not configured, emails are queued")
    if not audio.ffmpeg_available():
        log.error("audio: ffmpeg is not installed, voice messages cannot be converted")
    return ctx


def _key_ok(given: str | None, wanted: str) -> bool:
    return bool(wanted) and given is not None and hmac.compare_digest(given.encode(), wanted.encode())


_ENROLL_ID = re.compile(r"^[0-9a-f]{12}$")
_ENROLL_KEY = re.compile(r"^[A-Za-z0-9_-]{32,95}$")
ENROLL_MAX_MINUTES = 60


def _enrolled(db: DB, given: str | None) -> bool:
    """True when the key is one a watch registered for itself (only its SHA-256 is kept)."""
    if not given or not _ENROLL_KEY.match(given):
        return False
    sha = hashlib.sha256(given.encode()).hexdigest()
    return any(hmac.compare_digest(sha, row["sha"]) for row in db.query("SELECT sha FROM watchkey"))


async def _body(request: Request, limit: int) -> bytes:
    """The raw request body, refused above `limit` bytes."""
    declared = request.headers.get("content-length")
    if declared and declared.isdigit() and int(declared) > limit:
        raise TooLarge()
    chunks: list[bytes] = []
    size = 0
    async for chunk in request.stream():
        size += len(chunk)
        if size > limit:
            raise TooLarge()
        chunks.append(chunk)
    return b"".join(chunks)


def _calendar_state(ctx: Ctx) -> dict[str, Any]:
    cal = ctx.sheet.calendar
    if not isinstance(cal, CalendarService):
        return {"on": False}
    st = cal.status()
    return {"on": st.on, "events_this_week": st.events, "error": st.error, "read_at": st.at}


def _json(obj: Any, status: int = 200) -> Response:
    return Response(dumps(obj), status_code=status, media_type="application/json")


def create_app(settings: Settings | None = None, transport: httpx.BaseTransport | None = None,
               clock: Callable[[], int] | None = None, run_scheduler: bool = True) -> FastAPI:
    setup_logging()
    ctx = build_context(settings or Settings.from_env(), transport, clock)
    cfg = ctx.settings

    @contextlib.asynccontextmanager
    async def lifespan(_: FastAPI) -> AsyncIterator[None]:
        task = asyncio.create_task(scheduler.run(ctx)) if run_scheduler else None
        def check_whatsapp() -> None:
            ctx.wa.link_account()
            ctx.wa.log_health()

        link = asyncio.create_task(run_in_threadpool(check_whatsapp)) if run_scheduler else None
        yield
        if task:
            task.cancel()
        if link:
            await link  # it uses ctx.http; its calls time out by themselves
        ctx.http.close()
        ctx.db.close()

    app = FastAPI(title="Family watch", lifespan=lifespan, docs_url=None, redoc_url=None, openapi_url=None)
    app.state.ctx = ctx

    @app.middleware("http")
    async def guard(request: Request, call_next: Callable[[Request], Awaitable[Response]]) -> Response:
        """Auth for /v1 and /admin, and an access log without query strings or keys."""
        started = time.monotonic()
        path = request.url.path
        upload = request.method == "POST" and path.startswith("/v1/fw/")
        if path.startswith("/admin/") or upload:
            allowed = _key_ok(request.headers.get("x-admin-key"), cfg.admin_key)
        elif path == "/v1/enroll":
            allowed = True   # the route itself checks that a parent opened the window
        elif path.startswith("/v1/"):
            given = request.headers.get("x-watch-key")
            allowed = _key_ok(given, cfg.watch_key) or _enrolled(ctx.db, given)
        else:
            allowed = True
        if not allowed:
            response: Response = Response(status_code=401)
        else:
            try:
                response = await call_next(request)
            except TooLarge:
                response = Response(status_code=413)
            except Exception:
                log.exception("app: %s %s failed", request.method, path)
                response = Response(status_code=500)
        if path != "/healthz":
            log.info("%s %s %d %dms", request.method, path, response.status_code,
                     (time.monotonic() - started) * 1000)
        return response

    @app.get("/healthz")
    def healthz() -> Response:
        return _json({"ok": 1})

    # ---- the watch ---------------------------------------------------------

    @app.post("/v1/sync")
    async def sync(request: Request, background: BackgroundTasks) -> Response:
        raw = await _body(request, MAX_SYNC_BYTES)
        try:
            body = json.loads(raw)
            out, urgent = await run_in_threadpool(handle_sync, ctx, body)
        except (ValueError, BadRequest):
            return Response(status_code=400)
        if urgent:
            background.add_task(notify.urgent, ctx, urgent)
        if ctx.mailer.enabled and ctx.mailer.pending():
            background.add_task(ctx.mailer.flush)
        return _json(out)

    @app.get("/v1/word/{name}")
    def word(name: str) -> Response:
        blob = ctx.words.picture(name) if re.fullmatch(r"[a-z0-9.-]{1,32}", name) else None
        if blob is None:
            return Response(status_code=404)
        return Response(blob, media_type="application/octet-stream")

    @app.get("/v1/msg/{message_id}")
    def message(message_id: int) -> Response:
        row = ctx.db.one("SELECT path FROM message WHERE id=? AND path<>''", (message_id,))
        if row is None or not Path(row["path"]).exists():
            return Response(status_code=404)
        return FileResponse(row["path"], media_type="audio/wav")

    @app.post("/v1/voice")
    async def voice(request: Request, background: BackgroundTasks) -> Response:
        to = request.query_params.get("to", "")
        seconds = request.query_params.get("s", "0")
        if to not in ("1", "2") or not seconds.isdigit():
            return Response(status_code=400)
        data = await _body(request, MAX_VOICE_BYTES)
        try:
            info = audio.wav_info(data)
        except audio.AudioError:
            return Response(status_code=400)
        if info.format not in (audio.WAVE_PCM, audio.WAVE_IMA_ADPCM):
            return Response(status_code=400)

        def store() -> int:
            folder = cfg.data_dir.resolve() / "voice"
            folder.mkdir(parents=True, exist_ok=True)
            with ctx.db.tx():
                cur = ctx.db.execute(
                    "INSERT INTO voice (parent, s, t, path, state) VALUES (?, ?, ?, '', 'stored')",
                    (int(to), min(int(seconds), 3600), ctx.clock()))
                voice_id = int(cur.lastrowid or 0)
                path = folder / f"{voice_id}.wav"
                path.write_bytes(data)
                ctx.db.execute("UPDATE voice SET path=? WHERE id=?", (str(path), voice_id))
            return voice_id

        voice_id = await run_in_threadpool(store)
        log.info("voice: message %d for %s stored (%d s)", voice_id, PARENT_NAMES[int(to)], round(info.seconds))
        background.add_task(notify.voice_from_watch, ctx, voice_id)
        return _json({"ok": 1})

    @app.get("/v1/fw/{dev}/{filename}")
    def firmware_get(dev: str, filename: str) -> Response:
        ver = filename[:-4] if filename.endswith(".bin") else ""
        if dev != BOARD_ID or version_key(ver) is None or ctx.fw.get(ver) is None:
            return Response(status_code=404)
        return FileResponse(ctx.fw.path(ver), media_type="application/octet-stream")

    @app.post("/v1/fw/{dev}")
    async def firmware_upload(dev: str, request: Request) -> Response:
        if dev != BOARD_ID:
            return _json({"ok": 0, "err": f"this server only holds firmware for {BOARD_ID}"}, 404)
        image = await _body(request, MAX_IMAGE_BYTES)
        try:
            build = await run_in_threadpool(ctx.fw.upload, request.query_params.get("ver", ""), image)
        except FirmwareError as e:
            log.warning("firmware: upload refused: %s", e.reason)
            return _json({"ok": 0, "err": e.reason}, e.status)
        log.info("firmware: stored %s (%d bytes)", build.ver, build.n)
        return _json({"ok": 1, "ver": build.ver, "n": build.n, "sha": build.sha})

    # ---- WhatsApp ----------------------------------------------------------

    @app.get("/privacy")
    def privacy() -> Response:
        return HTMLResponse(PRIVACY_PAGE)

    @app.get("/wa/webhook")
    def wa_verify(request: Request) -> Response:
        q = request.query_params
        token = q.get("hub.verify_token")
        if q.get("hub.mode") == "subscribe" and _key_ok(token, cfg.wa_verify_token):
            return PlainTextResponse(q.get("hub.challenge", ""))
        return Response(status_code=403)

    @app.post("/wa/webhook")
    async def wa_webhook(request: Request, background: BackgroundTasks) -> Response:
        raw = await _body(request, MAX_WEBHOOK_BYTES)
        if not ctx.wa.signature_ok(raw, request.headers.get("x-hub-signature-256")):
            return Response(status_code=403)
        try:
            payload = json.loads(raw)
        except ValueError:
            return Response(status_code=400)
        inbound, recheck = await run_in_threadpool(ctx.wa.ingest, payload)
        for item in inbound:
            background.add_task(ctx.wa.process, item)
        for parent in recheck:
            background.add_task(ctx.wa.flush, parent)
        return _json({"ok": 1})

    # ---- a watch registers its own key --------------------------------------

    @app.post("/v1/enroll")
    async def enroll(request: Request) -> Response:
        """A new watch makes its own key and registers it here. Accepted only
        while a parent has the window open (POST /admin/enroll), and once."""
        raw = await _body(request, 1024)
        try:
            body = json.loads(raw)
        except ValueError:
            return Response(status_code=400)
        if not isinstance(body, dict):
            return Response(status_code=400)
        dev_id, key = body.get("id"), body.get("key")
        if not (isinstance(dev_id, str) and _ENROLL_ID.match(dev_id)
                and isinstance(key, str) and _ENROLL_KEY.match(key)):
            return Response(status_code=400)
        with ctx.db.tx():
            until = int(ctx.db.get("enroll_until") or 0)
            if ctx.clock() >= until:
                return Response(status_code=403)
            ctx.db.delete("enroll_until")
            ctx.db.execute(
                "INSERT INTO watchkey (id, sha, t) VALUES (?, ?, ?) "
                "ON CONFLICT(id) DO UPDATE SET sha=excluded.sha, t=excluded.t",
                (dev_id, hashlib.sha256(key.encode()).hexdigest(), ctx.clock()))
        log.info("enroll: watch %s registered a key", dev_id)
        return _json({"ok": 1})

    # ---- admin -------------------------------------------------------------

    @app.post("/admin/enroll")
    def admin_enroll(minutes: int = 10) -> Response:
        """Lets one watch register its key within the next few minutes."""
        minutes = max(1, min(ENROLL_MAX_MINUTES, minutes))
        until = ctx.clock() + minutes * 60
        ctx.db.put("enroll_until", str(until))
        return _json({"ok": 1, "until": until})

    @app.delete("/admin/enroll")
    def admin_unenroll(id: str = "") -> Response:
        """Closes the window; with id, also forgets that watch's key."""
        ctx.db.delete("enroll_until")
        gone = 0
        if id:
            gone = ctx.db.execute("DELETE FROM watchkey WHERE id=?", (id,)).rowcount
        return _json({"ok": 1, "removed": gone})

    @app.get("/admin/state")
    def admin_state() -> Response:
        state = ctx.sheet.current(fetch=False)
        device = ctx.db.one("SELECT * FROM device ORDER BY last_sync_at DESC LIMIT 1")
        newest = ctx.fw.newest()
        return _json({
            "last_sync": device["last_sync_at"] if device else None,
            "dev": device["dev"] if device else None,
            "fw": device["fw"] if device else None,
            "bat": [device["bat_mv"], device["bat_pct"], device["bat_state"]] if device else None,
            "watch_cfg": device["cfg_rev"] if device else None,
            "cfg_rev": state.cfg["rev"],
            "cfg_source": state.source,
            "tz": state.tz_name,
            "outbox_pending": ctx.wa.pending(),
            "email_pending": ctx.mailer.pending(),
            "sheet_problems": [vars(p) for p in state.problems],
            "sheet_error": state.error,
            "calendar": _calendar_state(ctx),
            "firmware": newest.ver if newest else None,
            "enrolled": [{"id": r["id"], "t": r["t"]} for r in ctx.db.query("SELECT id, t FROM watchkey ORDER BY t")],
            "enroll_open": int(ctx.db.get("enroll_until") or 0) > ctx.clock(),
            "on": {"sheet": cfg.sheet_enabled, "email": cfg.email_enabled, "whatsapp": cfg.wa_enabled,
                   "whatsapp_webhook": bool(cfg.wa_app_secret and cfg.wa_verify_token),
                   "ffmpeg": audio.ffmpeg_available(), "raqm": ctx.words.raqm},
        })

    @app.get("/admin/events")
    def admin_events(kind: str = "", hours: int = 24, limit: int = 500) -> Response:
        """The watch's own log, newest last: the battery curve ("bat"), the
        replayed day's marks ("rpl"), system events ("sys")."""
        kinds = tuple(k for k in kind.split(",") if k) or None
        end = ctx.clock() + 1
        rows = events_between(ctx.db, end - max(1, min(hours, 24 * 30)) * 3600, end, kinds)
        rows = rows[-max(1, min(limit, 5000)):]
        return _json({"ok": 1, "n": len(rows),
                      "ev": [[e.ts, e.kind, e.a, e.b, e.c] for e in rows]})

    @app.post("/admin/sheet/check")
    def admin_sheet_check(background: BackgroundTasks) -> Response:
        state = ctx.sheet.current(force=True)
        background.add_task(ctx.mailer.flush)
        return _json({"ok": 0 if any(p.fatal for p in state.problems) or state.error else 1,
                      "cfg_rev": state.cfg["rev"], "cfg_source": state.source, "error": state.error,
                      "problems": [vars(p) for p in state.problems]})

    @app.post("/admin/summary")
    def admin_summary(background: BackgroundTasks, send: int = 0, week: str = "") -> Response:
        try:
            day = date.fromisoformat(week) if week else None
        except ValueError:
            return _json({"ok": 0, "err": "week must be a date, YYYY-MM-DD"}, 400)
        data = summary.build_summary(ctx, day)
        page = summary.render_html(data)
        if send:
            ctx.mailer.enqueue(summary.subject(data), page)
            background.add_task(ctx.mailer.flush)
        return _json({"ok": 1, "sent": bool(send), "summary": data, "html": page})

    return app
