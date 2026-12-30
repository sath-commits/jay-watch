"""Shared test tools: a fake clock, a fake internet, and an app wired to both."""

from __future__ import annotations

import copy
import csv
import io
import hashlib
import hmac
import json
import struct
from datetime import datetime
from pathlib import Path
from typing import Any, Callable, Iterator
from zoneinfo import ZoneInfo

import httpx
import pytest
from fastapi.testclient import TestClient

from app.config import Settings
from app.context import Ctx
from app.main import create_app

HERE = Path(__file__).resolve().parent
FULL_FIXTURE = HERE / "fixtures" / "sheet_full.json"
STARTING_FIXTURE = HERE.parent / "data" / "sheet_default.json"
LA = ZoneInfo("America/Los_Angeles")

WATCH_KEY = "watch-key-for-tests"
ADMIN_KEY = "admin-key-for-tests"
PARENT1_PHONE = "14155550101"
PARENT2_PHONE = "14155550102"
PHONE_ID = "111222333444"
APP_SECRET = "app-secret-for-tests"
VERIFY_TOKEN = "verify-token-for-tests"
WA_TOKEN = "wa-token-for-tests"
WATCH = {"X-Watch-Key": WATCH_KEY}
ADMIN = {"X-Admin-Key": ADMIN_KEY}


def at(year: int, month: int, day: int, hour: int = 0, minute: int = 0, second: int = 0) -> int:
    """UTC seconds of a Los Angeles local time."""
    return int(datetime(year, month, day, hour, minute, second, tzinfo=LA).timestamp())


# Wednesday 16 December 2026, 3:00 PM in Los Angeles.
NOW = at(2026, 12, 16, 15, 0)


class Clock:
    def __init__(self, now: int = NOW) -> None:
        self.now = now

    def __call__(self) -> int:
        return self.now

    def advance(self, seconds: int) -> None:
        self.now += seconds


class Net:
    """A fake internet for httpx: records every request and plays Meta, Google and Resend."""

    def __init__(self) -> None:
        self.requests: list[httpx.Request] = []
        self.wa_fail: list[tuple[int, int]] = []  # (http status, error code) for the next /messages calls
        self.wa_fail_templates = False
        self.media: dict[str, bytes] = {}
        self.wa_health: dict[str, Any] = {}
        self.wa_scopes: list[dict[str, Any]] = []
        self.wa_numbers: dict[str, list[str]] = {}
        self.sheet: dict[str, list[list[Any]]] | None = None
        self.sheet_status = 200
        self.resend_status = 200
        self._ids = 0

    def _next(self, prefix: str) -> str:
        self._ids += 1
        return f"{prefix}{self._ids}"

    def __call__(self, request: httpx.Request) -> httpx.Response:
        self.requests.append(request)
        host, path = request.url.host, request.url.path
        if host == "api.resend.com":
            return httpx.Response(self.resend_status, json={"id": self._next("email-")})
        if host == "oauth2.googleapis.com":
            return httpx.Response(200, json={"access_token": "google-token", "expires_in": 3600,
                                             "token_type": "Bearer"})
        if host == "sheets.googleapis.com":
            if self.sheet_status != 200:
                return httpx.Response(self.sheet_status, json={"error": {"code": self.sheet_status}})
            assert self.sheet is not None
            ranges = [{"range": name, "values": copy.deepcopy(rows)} if rows else {"range": name}
                      for name, rows in self.sheet.items()]
            return httpx.Response(200, json={"spreadsheetId": "sheet", "valueRanges": ranges})
        if host == "docs.google.com":
            if self.sheet_status in (401, 403):
                return httpx.Response(self.sheet_status, content=b"<!DOCTYPE html>sign in",
                                      headers={"content-type": "text/html; charset=utf-8"})
            if self.sheet_status != 200:
                return httpx.Response(self.sheet_status, content=b"")
            assert self.sheet is not None
            names = list(self.sheet)
            gid = int(request.url.params["gid"])
            if gid >= len(names):
                return httpx.Response(400, content=b"")
            out = io.StringIO(newline="")
            width = max((len(r) for r in self.sheet[names[gid]]), default=0)
            writer = csv.writer(out)
            for row in self.sheet[names[gid]]:
                writer.writerow([str(c) for c in row] + [""] * (width - len(row)))
            return httpx.Response(200, content=out.getvalue().encode("utf-8"),
                                  headers={"content-type": "text/csv"})
        if host == "lookaside.fbsbx.com":
            return httpx.Response(200, content=self.media[path.rsplit("/", 1)[-1]])
        if host == "graph.facebook.com":
            if path.endswith("/messages"):
                body = json.loads(request.content)
                if body["type"] == "template" and self.wa_fail_templates:
                    return httpx.Response(400, json={"error": {"code": 132001, "message": "no such template"}})
                if body["type"] != "template" and self.wa_fail:
                    status, code = self.wa_fail.pop(0)
                    return httpx.Response(status, json={"error": {"code": code, "message": f"failed {code}"}})
                return httpx.Response(200, json={"messaging_product": "whatsapp",
                                                 "messages": [{"id": self._next("wamid.out")}]})
            if path.endswith("/debug_token"):
                return httpx.Response(200, json={"data": {"granular_scopes": self.wa_scopes}})
            if path.endswith("/phone_numbers"):
                return httpx.Response(200, json={"data": [{"id": n} for n in self.wa_numbers[path.split("/")[-2]]]})
            if path.endswith("/subscribed_apps"):
                return httpx.Response(200, json={"success": True})
            if path.endswith("/media"):
                return httpx.Response(200, json={"id": self._next("media-up-")})
            if request.url.params.get("fields") == "health_status":
                return httpx.Response(200, json={"health_status": self.wa_health})
            media_id = path.rsplit("/", 1)[-1]
            if media_id in self.media:
                return httpx.Response(200, json={"url": f"https://lookaside.fbsbx.com/whatsapp/{media_id}",
                                                 "mime_type": "audio/ogg"})
            return httpx.Response(404, json={"error": {"code": 100, "message": "no such media"}})
        return httpx.Response(599)

    def to_host(self, host: str) -> list[httpx.Request]:
        return [r for r in self.requests if r.url.host == host]

    @property
    def wa_sent(self) -> list[dict[str, Any]]:
        """Bodies of every POST /messages, in order."""
        return [json.loads(r.content) for r in self.requests
                if r.url.host == "graph.facebook.com" and r.url.path.endswith("/messages")]

    def wa_texts(self, to: str | None = None) -> list[str]:
        return [m["text"]["body"] for m in self.wa_sent if m["type"] == "text" and (to is None or m["to"] == to)]

    def wa_of_type(self, kind: str, to: str | None = None) -> list[dict[str, Any]]:
        return [m for m in self.wa_sent if m["type"] == kind and (to is None or m["to"] == to)]

    @property
    def emails(self) -> list[dict[str, Any]]:
        return [json.loads(r.content) for r in self.to_host("api.resend.com")]


class Harness:
    """One running app with its fake clock and fake internet."""

    def __init__(self, tmp_path: Path, **overrides: Any) -> None:
        self.tmp_path = tmp_path
        self.clock = Clock()
        self.net = Net()
        self.overrides = overrides
        self.client: TestClient
        self.ctx: Ctx
        self.start()

    def settings(self) -> Settings:
        base: dict[str, Any] = dict(
            watch_key=WATCH_KEY, tamil_words=True, admin_key=ADMIN_KEY, data_dir=self.tmp_path / "data",
            sheet_fixture=str(FULL_FIXTURE), resend_api_key="resend-key-for-tests",
            email_to=("lead@example.com",), wa_token=WA_TOKEN, wa_phone_id=PHONE_ID,
            wa_verify_token=VERIFY_TOKEN, wa_app_secret=APP_SECRET,
            parents={1: PARENT1_PHONE, 2: PARENT2_PHONE})
        base.update(self.overrides)
        return Settings(**base)

    def start(self) -> None:
        app = create_app(self.settings(), transport=httpx.MockTransport(self.net), clock=self.clock,
                         run_scheduler=False)
        self.ctx = app.state.ctx
        self.client = TestClient(app)
        self.client.__enter__()

    def stop(self) -> None:
        self.client.__exit__(None, None, None)

    def restart(self) -> None:
        self.stop()
        self.start()

    def sync(self, **fields: Any) -> dict[str, Any]:
        body: dict[str, Any] = {"v": 1, "dev": "watch-206", "fw": "1.0.0", "t": self.clock.now, "cfg": "",
                                "words": "", "msg": 0, "bat": [3920, 71, 0], "seq": 0, "ev": []}
        body.update(fields)
        response = self.client.post("/v1/sync", headers=WATCH, content=json.dumps(body))
        assert response.status_code == 200, response.text
        return response.json()

    def webhook(self, payload: dict[str, Any], signature: str | None = None) -> httpx.Response:
        raw = json.dumps(payload).encode()
        if signature is None:
            signature = "sha256=" + hmac.new(APP_SECRET.encode(), raw, hashlib.sha256).hexdigest()
        return self.client.post("/wa/webhook", content=raw, headers={"X-Hub-Signature-256": signature,
                                                                     "Content-Type": "application/json"})

    def parent_writes(self, phone: str, kind: str = "text", media_id: str = "", wamid: str | None = None) -> httpx.Response:
        return self.webhook(wa_payload(phone, kind, media_id, wamid or self.net._next("wamid.in"), self.clock.now))

    def ids(self) -> dict[str, int]:
        cfg = self.ctx.sheet.current(fetch=False).cfg
        return {item["n"]: item["id"] for item in cfg["act"] + cfg["rew"]}


def wa_payload(sender: str, kind: str = "text", media_id: str = "", wamid: str = "wamid.in0",
               timestamp: int = NOW, phone_id: str = PHONE_ID) -> dict[str, Any]:
    message: dict[str, Any] = {"from": sender, "id": wamid, "timestamp": str(timestamp), "type": kind}
    if kind == "audio":
        message["audio"] = {"id": media_id, "mime_type": "audio/ogg; codecs=opus", "voice": True}
    else:
        message["text"] = {"body": "hello"}
    value = {"messaging_product": "whatsapp",
             "metadata": {"display_phone_number": "15550009999", "phone_number_id": phone_id},
             "contacts": [{"profile": {"name": "A parent"}, "wa_id": sender}], "messages": [message]}
    return {"object": "whatsapp_business_account", "entry": [{"id": "waba", "changes": [
        {"field": "messages", "value": value}]}]}


def firmware_image(version: str, project: str = "jay-watch", size: int = 4096) -> bytes:
    """A fake ESP-IDF app image with a real esp_app_desc_t at offset 32."""
    header = bytes([0xE9]) + bytes(23)
    segment = struct.pack("<II", 0x3C000020, size)
    desc = struct.pack("<I", 0xABCD5432) + bytes(12)
    desc += version.encode().ljust(32, b"\0") + project.encode().ljust(32, b"\0")
    desc = desc.ljust(256, b"\0")
    return (header + segment + desc).ljust(size, b"\xA5")


@pytest.fixture
def harness(tmp_path: Path) -> Iterator[Harness]:
    h = Harness(tmp_path)
    yield h
    h.stop()


@pytest.fixture
def make_harness(tmp_path: Path) -> Iterator[Callable[..., Harness]]:
    made: list[Harness] = []

    def make(**overrides: Any) -> Harness:
        h = Harness(tmp_path, **overrides)
        made.append(h)
        return h

    yield make
    for h in made:
        h.stop()
