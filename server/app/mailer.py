"""Email through Resend. Every email is stored first, then sent in the background."""

from __future__ import annotations

import base64
import logging
from pathlib import Path
from typing import Any, Callable

import httpx

from .config import Settings
from .db import DB

log = logging.getLogger("email")

RESEND_URL = "https://api.resend.com/emails"
MAX_ATTEMPTS = 5
KEEP_QUEUED_SECONDS = 14 * 86400
TO_PARENT1, TO_PARENT2, TO_BOTH = "dad", "mom", "both"  # who an email is for; "" is EMAIL_TO


class Mailer:
    def __init__(self, settings: Settings, db: DB, client: httpx.Client, clock: Callable[[], int]) -> None:
        self.settings = settings
        self.db = db
        self.client = client
        self.clock = clock

    @property
    def enabled(self) -> bool:
        return self.settings.email_enabled

    def enqueue(self, subject: str, html: str, attach: Path | None = None, who: str = "") -> int:
        """`attach` is read when the email goes out, so the file must stay until then."""
        cur = self.db.execute(
            "INSERT INTO email (created_at, subject, html, attach, who, state) VALUES (?, ?, ?, ?, ?, 'queued')",
            (self.clock(), subject, html, str(attach or ""), who))
        if not self.enabled:
            log.info('email: not configured, queued "%s"', subject)
        return int(cur.lastrowid or 0)

    def recipients(self, who: str) -> list[str]:
        lead, mom = list(self.settings.email_to), self.settings.email_parent2
        if who == TO_PARENT1:
            extra = self.settings.email_parent1_voice
            return lead + [a for a in (extra,) if a and a not in lead]
        if not mom or not who:
            return lead
        return [mom] if who == TO_PARENT2 else lead + [a for a in (mom,) if a not in lead]

    def pending(self) -> int:
        row = self.db.one("SELECT COUNT(*) AS n FROM email WHERE state='queued'")
        return int(row["n"]) if row else 0

    def flush(self, limit: int = 5) -> int:
        """Send queued emails, oldest first. Returns how many went out."""
        if not self.enabled:
            return 0
        now = self.clock()
        self.db.execute("UPDATE email SET state='expired' WHERE state='queued' AND created_at < ?",
                        (now - KEEP_QUEUED_SECONDS,))
        sent = 0
        rows = self.db.query("SELECT id, subject, html, attach, who FROM email WHERE state='queued' ORDER BY id LIMIT ?",
                             (limit,))
        for row in rows:
            error = self._send(row["subject"], row["html"], row["attach"], row["who"])
            if error is None:
                self.db.execute("UPDATE email SET state='sent', sent_at=? WHERE id=?", (now, row["id"]))
                log.info('email: sent "%s"', row["subject"])
                sent += 1
            else:
                self.db.execute(
                    "UPDATE email SET attempts=attempts+1, last_error=?, "
                    "state=CASE WHEN attempts+1>=? THEN 'failed' ELSE 'queued' END WHERE id=?",
                    (error, MAX_ATTEMPTS, row["id"]))
                log.warning('email: "%s" not sent: %s', row["subject"], error)
                break
        return sent

    def _send(self, subject: str, html: str, attach: str = "", who: str = "") -> str | None:
        payload: dict[str, Any] = {"from": self.settings.email_from, "to": self.recipients(who),
                   "subject": subject, "html": html}
        if attach:
            try:
                content = Path(attach).read_bytes()
            except OSError:
                return "the attached file is gone"
            kind = "audio/mpeg" if attach.endswith(".mp3") else "audio/ogg"
            payload["attachments"] = [{"filename": f"voice-message{Path(attach).suffix}", "content_type": kind,
                                       "content": base64.b64encode(content).decode("ascii")}]
        try:
            response = self.client.post(RESEND_URL, json=payload, timeout=20.0,
                                        headers={"Authorization": f"Bearer {self.settings.resend_api_key}"})
        except httpx.HTTPError as e:
            return type(e).__name__
        if response.status_code >= 300:
            return f"HTTP {response.status_code}"
        return None
