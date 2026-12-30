"""WhatsApp Cloud API: the parents' side of voice messages and alerts.

Inbound: a parent's voice note becomes the watch's next message.
Outbound: every text or voice note goes through the `outbox` table, because
WhatsApp only lets a business number send free-form messages within 24 hours
of the person's last message. Outside that window the item waits, the parent
gets the approved template asking for a reply, and the queue is sent in order
when the reply arrives.
"""

from __future__ import annotations

import hashlib
import hmac
import logging
import re
import tempfile
import threading
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable
from zoneinfo import ZoneInfo

import httpx

from . import audio
from .config import CHILD, CHILD_START, PARENT_NAMES, Settings
from .db import DB
from .util import fmt_when, mask

log = logging.getLogger("whatsapp")

GRAPH_VERSION = "v24.0"
GRAPH_URL = f"https://graph.facebook.com/{GRAPH_VERSION}"
TIMEOUT = 15.0

WINDOW_SECONDS = 23 * 3600 + 55 * 60  # WhatsApp allows 24 h; stay 5 minutes inside it
TEMPLATE_EVERY_SECONDS = 6 * 3600
KEEP_QUEUED_SECONDS = 7 * 86400
MAX_ATTEMPTS = 8
MAX_MEDIA_BYTES = 16 * 1024 * 1024
LATE_NOTE_SECONDS = 3600

ERR_REENGAGE = 131047  # more than 24 hours since the person last wrote
ERR_INVALID_PARAM = 100
ERR_TOKEN = 190
QUIET_TYPES = {"reaction", "system", "unsupported"}
TRANSIENT_CODES = {4, 80007, 130429, 131000, 131016, 131048, 131056, 133004}

TEXT_VOICE_OK = f"Sent to {CHILD}'s watch. It arrives at the next sync."
TEXT_VOICE_CUT = f"Sent to {CHILD}'s watch (the first 60 seconds of it). It arrives at the next sync."
TEXT_VOICE_FAILED = "Sorry, that voice note could not be prepared for the watch. Please send it again."
TEXT_ONLY_VOICE = (f"{CHILD_START}'s watch plays voice notes only. Send a voice note here and it arrives "
                   "at the next sync.")
TEXT_HER_VOICE_FAILED = f"{CHILD_START} sent you a voice message from the watch, but it could not be converted."

# The approved template (scripts/create_wa_template.py submits exactly this).
TEMPLATE_BODY = "Your child's watch has a message for you. Reply to this chat to receive it."


def _scrub(text: str) -> str:
    """Error text for logs: long digit runs (phone numbers, ids) are masked."""
    return re.sub(r"\d{7,}", lambda m: mask(m.group(0)), text)[:160]


class WaError(Exception):
    def __init__(self, status: int, code: int, message: str) -> None:
        super().__init__(f"HTTP {status} code {code}: {_scrub(message)}")
        self.status = status
        self.code = code

    @property
    def reengage(self) -> bool:
        return self.code == ERR_REENGAGE

    @property
    def auth(self) -> bool:
        return self.code == ERR_TOKEN or self.status == 401

    @property
    def transient(self) -> bool:
        return self.status == 0 or self.status == 429 or self.status >= 500 or self.code in TRANSIENT_CODES


@dataclass(frozen=True)
class Inbound:
    parent: int
    kind: str  # "audio", "other", or "quiet" (a reaction: nothing to answer)
    media_id: str
    t: int


class WhatsApp:
    def __init__(self, settings: Settings, db: DB, client: httpx.Client, clock: Callable[[], int],
                 msg_dir: Path, tz: Callable[[], ZoneInfo]) -> None:
        self.settings = settings
        self.db = db
        self.client = client
        self.clock = clock
        self.msg_dir = msg_dir
        self.tz = tz
        self._flush_lock = threading.Lock()
        with db.tx():
            for parent in PARENT_NAMES:
                db.execute("INSERT OR IGNORE INTO parent (id) VALUES (?)", (parent,))
        if not self.enabled:
            log.info("whatsapp: not configured, messages for the parents are queued")

    @property
    def enabled(self) -> bool:
        return self.settings.wa_enabled

    # ---- Graph API calls -------------------------------------------------

    def _headers(self) -> dict[str, str]:
        return {"Authorization": f"Bearer {self.settings.wa_token}"}

    def _call(self, method: str, url: str, **kwargs: Any) -> httpx.Response:
        try:
            response = self.client.request(method, url, headers=self._headers(), timeout=TIMEOUT, **kwargs)
        except httpx.HTTPError as e:
            raise WaError(0, 0, type(e).__name__) from e
        if response.status_code >= 300:
            code, message = 0, ""
            try:
                error = response.json().get("error", {})
                code, message = int(error.get("code", 0)), str(error.get("message", ""))
            except Exception:
                pass
            raise WaError(response.status_code, code, message)
        return response

    def link_account(self) -> bool:
        """Once per start: have Meta pass this number's messages on to the app.

        A verified webhook is not enough: the WhatsApp account that owns the
        number must also be subscribed to the app, and the dashboard does not
        always do it. The account is found from the token's own permissions
        or WA_BUSINESS_ID, and only the one that holds WA_PHONE_ID is touched. Safe to repeat.
        """
        if not self.enabled:
            return False
        try:
            token = self._call("GET", f"{GRAPH_URL}/debug_token",
                               params={"input_token": self.settings.wa_token}).json().get("data") or {}
            accounts = {str(target) for scope in token.get("granular_scopes") or []
                        if str(scope.get("scope", "")).startswith("whatsapp_business_")
                        for target in scope.get("target_ids") or []}
            if self.settings.wa_business_id:
                accounts.add(self.settings.wa_business_id)
            for account in sorted(accounts):
                numbers = self._call("GET", f"{GRAPH_URL}/{account}/phone_numbers",
                                     params={"fields": "id", "limit": 100}).json().get("data") or []
                if any(str(n.get("id")) == self.settings.wa_phone_id for n in numbers):
                    self._call("POST", f"{GRAPH_URL}/{account}/subscribed_apps")
                    log.info("whatsapp: linked, Meta passes this number's messages to the app")
                    return True
            log.warning("whatsapp: not linked: %d account(s) known, none holds WA_PHONE_ID (set WA_BUSINESS_ID); "
                        "token type %s, permissions %s", len(accounts), token.get("type", "?"),
                        ", ".join(sorted(str(s) for s in token.get("scopes") or [])) or "none")
        except WaError as e:
            log.warning("whatsapp: not linked: %s", e)
        except Exception as e:
            log.warning("whatsapp: not linked: %s", type(e).__name__)
        return False

    def _message(self, to: str, payload: dict[str, Any]) -> str:
        """POST /messages. Returns WhatsApp's id for the message."""
        body = {"messaging_product": "whatsapp", "recipient_type": "individual", "to": to, **payload}
        data = self._call("POST", f"{GRAPH_URL}/{self.settings.wa_phone_id}/messages", json=body).json()
        messages = data.get("messages") or [{}]
        return str(messages[0].get("id", ""))

    def send_text(self, to: str, text: str) -> str:
        return self._message(to, {"type": "text", "text": {"preview_url": False, "body": text}})

    def send_template(self, to: str) -> str:
        return self._message(to, {"type": "template", "template": {
            "name": self.settings.wa_template, "language": {"code": self.settings.wa_template_lang}}})

    def upload_media(self, path: Path) -> str:
        """Upload an Ogg/Opus file. Returns the media id."""
        files = {"file": (path.name, path.read_bytes(), "audio/ogg")}
        data = {"messaging_product": "whatsapp", "type": "audio/ogg"}
        return str(self._call("POST", f"{GRAPH_URL}/{self.settings.wa_phone_id}/media",
                              data=data, files=files).json()["id"])

    def send_audio(self, to: str, media_id: str) -> str:
        """An audio message marked as a voice note (Ogg/Opus)."""
        try:
            return self._message(to, {"type": "audio", "audio": {"id": media_id, "voice": True}})
        except WaError as e:
            if e.code != ERR_INVALID_PARAM:
                raise
            # An API version without the `voice` flag: send it as plain audio.
            return self._message(to, {"type": "audio", "audio": {"id": media_id}})

    def download_media(self, media_id: str) -> bytes:
        """Two steps: media id -> URL, then the bytes, both with the bearer token."""
        url = self._call("GET", f"{GRAPH_URL}/{media_id}").json().get("url")
        if not url or not str(url).startswith("https://"):
            raise WaError(0, 0, "media without a usable URL")
        content = self._call("GET", str(url)).content
        if len(content) > MAX_MEDIA_BYTES:
            raise WaError(0, 0, "media too large")
        return content

    # ---- the 24 hour window and the outbox --------------------------------

    def window_open(self, parent: int) -> bool:
        row = self.db.one("SELECT last_inbound_at FROM parent WHERE id=?", (parent,))
        last = row["last_inbound_at"] if row else None
        return last is not None and self.clock() - int(last) < WINDOW_SECONDS

    def pending(self) -> int:
        row = self.db.one("SELECT COUNT(*) AS n FROM outbox WHERE state='queued'")
        return int(row["n"]) if row else 0

    def enqueue_text(self, parent: int, text: str) -> int:
        cur = self.db.execute(
            "INSERT INTO outbox (parent, kind, body, created_at, state) VALUES (?, 'text', ?, ?, 'queued')",
            (parent, text, self.clock()))
        return int(cur.lastrowid or 0)

    def enqueue_audio(self, parent: int, ogg_path: Path) -> int:
        cur = self.db.execute(
            "INSERT INTO outbox (parent, kind, path, created_at, state) VALUES (?, 'audio', ?, ?, 'queued')",
            (parent, str(ogg_path), self.clock()))
        return int(cur.lastrowid or 0)

    def take_unsent(self, waiting_seconds: int, closed_seconds: int) -> list[Any]:
        """Messages WhatsApp refused, or could not take in time, for the email instead.

        The time is `closed_seconds` for a parent outside the 24 h window, else `waiting_seconds`.

        They are marked `emailed`, so WhatsApp does not send them later as well.
        The short answers to a parent's own message are left out.
        """
        with self._flush_lock, self.db.tx():
            now = self.clock()
            wait = {p: waiting_seconds if self.window_open(p) else closed_seconds for p in PARENT_NAMES}
            rows = [r for r in self.db.query(
                "SELECT * FROM outbox WHERE state IN ('failed','queued') AND body NOT IN (?, ?) ORDER BY id",
                (TEXT_ONLY_VOICE, TEXT_VOICE_OK))
                if r["state"] == "failed" or now - r["created_at"] >= wait.get(r["parent"], waiting_seconds)]
            for row in rows:
                self.db.execute("UPDATE outbox SET state='emailed' WHERE id=?", (row["id"],))
        return rows

    def log_health(self) -> None:
        """Once per start: Meta's own word on whether this number may send, and why not."""
        if not self.enabled:
            return
        try:
            health = self._call("GET", f"{GRAPH_URL}/{self.settings.wa_phone_id}",
                                params={"fields": "health_status"}).json().get("health_status") or {}
            log.info("whatsapp: can send: %s", health.get("can_send_message", "?"))
            for entity in health.get("entities") or []:
                for error in entity.get("errors") or []:
                    log.warning("whatsapp: %s is %s: %s %s (%s)", entity.get("entity_type", "?"),
                                entity.get("can_send_message", "?"), error.get("error_code", "?"),
                                error.get("error_description", ""), error.get("possible_solution", ""))
        except WaError as e:
            log.warning("whatsapp: health not read: %s", e)
        except Exception as e:
            log.warning("whatsapp: health not read: %s", type(e).__name__)

    def tell_parents(self, text: str) -> None:
        """Queue a text for both parents and try to send it now."""
        for parent in PARENT_NAMES:
            self.enqueue_text(parent, text)
        self.flush_all()

    def flush_all(self) -> None:
        for parent in PARENT_NAMES:
            self.flush(parent)

    def flush_due(self) -> None:
        """Called every minute: retry what is queued for parents whose window is open."""
        for parent in PARENT_NAMES:
            if self.enabled and self.window_open(parent):
                self.flush(parent)

    def flush(self, parent: int) -> None:
        """Send a parent's queue in order, or ask for a reply when the window is closed."""
        with self._flush_lock:
            now = self.clock()
            self.db.execute(
                "UPDATE outbox SET state='expired' WHERE state='queued' AND parent=? AND created_at<?",
                (parent, now - KEEP_QUEUED_SECONDS))
            rows = self.db.query("SELECT * FROM outbox WHERE state='queued' AND parent=? ORDER BY id", (parent,))
            if not rows:
                return
            who = PARENT_NAMES[parent]
            to = self.settings.parents.get(parent)
            if not self.enabled or not to:
                log.info("whatsapp: not configured, %d message(s) for %s stay queued", len(rows), who)
                return
            if not self.window_open(parent):
                self._ask_for_reply(parent, to, len(rows))
                return
            for row in rows:
                if row["next_try_at"] > now:
                    break
                try:
                    wamid = self._send_item(to, row, now)
                except WaError as e:
                    if e.reengage:
                        log.info("whatsapp: the 24 h window for %s is closed, %d message(s) wait", who, len(rows))
                        self.db.execute("UPDATE parent SET last_inbound_at=NULL WHERE id=?", (parent,))
                        self._ask_for_reply(parent, to, len(rows))
                        break
                    attempts = int(row["attempts"]) + (0 if e.auth else 1)
                    if e.auth or (e.transient and attempts < MAX_ATTEMPTS):
                        wait = 600 if e.auth else min(60 * 2 ** attempts, 3600)
                        self.db.execute("UPDATE outbox SET attempts=?, next_try_at=?, last_error=? WHERE id=?",
                                        (attempts, now + wait, str(e), row["id"]))
                        log.warning("whatsapp: send to %s failed, will retry: %s", who, e)
                        break
                    self.db.execute("UPDATE outbox SET state='failed', attempts=?, last_error=? WHERE id=?",
                                    (attempts, str(e), row["id"]))
                    log.error("whatsapp: message %d for %s dropped: %s", row["id"], who, e)
                    continue
                self.db.execute("UPDATE outbox SET state='sent', wamid=?, sent_at=? WHERE id=?",
                                (wamid, now, row["id"]))
                log.info("whatsapp: sent %s to %s", row["kind"], who)

    def _send_item(self, to: str, row: Any, now: int) -> str:
        if row["kind"] == "audio":
            media_id = row["body"]
            if not media_id:
                media_id = self.upload_media(Path(row["path"]))
                self.db.execute("UPDATE outbox SET body=? WHERE id=?", (media_id, row["id"]))
            return self.send_audio(to, media_id)
        text = row["body"]
        if now - int(row["created_at"]) > LATE_NOTE_SECONDS:
            text += f"\n(This was waiting since {fmt_when(int(row['created_at']), self.tz())}.)"
        return self.send_text(to, text)

    def _ask_for_reply(self, parent: int, to: str, waiting: int) -> bool:
        """Send the approved template, at most once per 6 hours per parent."""
        now = self.clock()
        row = self.db.one("SELECT last_template_at FROM parent WHERE id=?", (parent,))
        last = row["last_template_at"] if row else None
        who = PARENT_NAMES[parent]
        if last is not None and now - int(last) < TEMPLATE_EVERY_SECONDS:
            log.info("whatsapp: %d message(s) wait for %s to reply (template already sent)", waiting, who)
            return False
        try:
            self.send_template(to)
        except WaError as e:
            log.warning("whatsapp: template to %s failed: %s", who, e)
            return False
        self.db.execute("UPDATE parent SET last_template_at=? WHERE id=?", (now, parent))
        log.info("whatsapp: asked %s to reply, %d message(s) wait", who, waiting)
        return True

    # ---- the webhook -------------------------------------------------------

    def signature_ok(self, body: bytes, header: str | None) -> bool:
        """X-Hub-Signature-256: sha256=<HMAC of the raw body with the app secret>."""
        secret = self.settings.wa_app_secret
        if not secret or not header or not header.startswith("sha256="):
            return False
        expected = hmac.new(secret.encode("utf-8"), body, hashlib.sha256).hexdigest()
        return hmac.compare_digest(expected, header[7:].strip().lower())

    def ingest(self, payload: Any) -> tuple[list[Inbound], set[int]]:
        """Record a webhook delivery. Fast: no network, no ffmpeg.

        Returns the parents' new messages to process, and the parents whose
        queue should be looked at again (a send bounced off the 24 h rule).
        """
        inbound: list[Inbound] = []
        recheck: set[int] = set()
        now = self.clock()
        entries = payload.get("entry", []) if isinstance(payload, dict) else []
        for entry in entries if isinstance(entries, list) else []:
            for change in (entry.get("changes") or []) if isinstance(entry, dict) else []:
                value = change.get("value") if isinstance(change, dict) else None
                if not isinstance(value, dict):
                    continue
                number_id = str((value.get("metadata") or {}).get("phone_number_id", ""))
                if number_id and self.settings.wa_phone_id and number_id != self.settings.wa_phone_id:
                    continue  # another number of the same WhatsApp account
                for message in value.get("messages") or []:
                    item = self._ingest_message(message, now)
                    if item:
                        inbound.append(item)
                for status in value.get("statuses") or []:
                    parent = self._ingest_status(status)
                    if parent:
                        recheck.add(parent)
        return inbound, recheck

    def _ingest_message(self, message: Any, now: int) -> Inbound | None:
        if not isinstance(message, dict):
            return None
        sender = str(message.get("from", ""))
        parent = self.settings.parent_of(sender)
        if parent is None:
            log.warning("whatsapp: ignored a message from %s (not a parent)", mask(sender))
            return None
        wamid = str(message.get("id", ""))
        if wamid:
            cur = self.db.execute("INSERT OR IGNORE INTO wa_seen (wamid, t) VALUES (?, ?)", (wamid, now))
            if cur.rowcount == 0:
                return None  # WhatsApp delivered this one before
        try:
            sent_at = min(int(message.get("timestamp", now)), now)
        except (TypeError, ValueError):
            sent_at = now
        self.db.execute(
            "UPDATE parent SET last_inbound_at=MAX(COALESCE(last_inbound_at, 0), ?) WHERE id=?", (sent_at, parent))
        kind = str(message.get("type", ""))
        media_id = str((message.get("audio") or {}).get("id", "")) if kind == "audio" else ""
        log.info("whatsapp: %s from %s", kind or "message", PARENT_NAMES[parent])
        if media_id:
            return Inbound(parent, "audio", media_id, sent_at)
        return Inbound(parent, "quiet" if kind in QUIET_TYPES else "other", "", sent_at)

    def _ingest_status(self, status: Any) -> int | None:
        """A send that WhatsApp accepted can still fail later; it tells us here."""
        if not isinstance(status, dict) or status.get("status") != "failed":
            return None
        row = self.db.one("SELECT id, parent FROM outbox WHERE wamid=? AND state='sent'", (str(status.get("id", "")),))
        if row is None:
            return None
        codes = {int(e.get("code", 0)) for e in status.get("errors") or [] if isinstance(e, dict)}
        if ERR_REENGAGE in codes:
            self.db.execute("UPDATE outbox SET state='queued', wamid=NULL, sent_at=NULL WHERE id=?", (row["id"],))
            self.db.execute("UPDATE parent SET last_inbound_at=NULL WHERE id=?", (row["parent"],))
            return int(row["parent"])
        self.db.execute("UPDATE outbox SET state='failed', last_error=? WHERE id=?",
                        (f"delivery failed, codes {sorted(codes)}", row["id"]))
        log.error("whatsapp: message %d to %s was not delivered, codes %s", row["id"],
                  PARENT_NAMES.get(row["parent"], "?"), sorted(codes))
        return None

    def process(self, item: Inbound) -> None:
        """The slow part of an inbound message: fetch, convert, store, confirm."""
        if item.kind == "audio":
            try:
                cut = self._store_voice_note(item)
                reply = TEXT_VOICE_CUT if cut else TEXT_VOICE_OK
            except (WaError, audio.AudioError, OSError) as e:
                log.error("whatsapp: voice note from %s not stored: %s", PARENT_NAMES[item.parent], e)
                reply = TEXT_VOICE_FAILED
        elif item.kind == "quiet":
            reply = ""
        else:
            reply = TEXT_ONLY_VOICE
        if reply:
            self.enqueue_text(item.parent, reply)
        self.flush(item.parent)

    def _store_voice_note(self, item: Inbound) -> bool:
        """Download and convert a voice note, and file it as the watch's next message."""
        data = self.download_media(item.media_id)
        self.msg_dir.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=self.msg_dir) as tmp:
            source, converted = Path(tmp) / "in", Path(tmp) / "out.wav"
            source.write_bytes(data)
            info, cut = audio.to_watch_wav(source, converted)
            with self.db.tx():
                cur = self.db.execute(
                    "INSERT INTO message (parent, t, s, n, path) VALUES (?, ?, ?, ?, '')",
                    (item.parent, item.t, max(1, round(info.seconds)), info.size))
                message_id = int(cur.lastrowid or 0)
                final = self.msg_dir / f"{message_id}.wav"
                converted.replace(final)
                self.db.execute("UPDATE message SET path=? WHERE id=?", (str(final), message_id))
        log.info("whatsapp: voice note from %s is message %d (%d s)", PARENT_NAMES[item.parent],
                 message_id, round(info.seconds))
        return cut
