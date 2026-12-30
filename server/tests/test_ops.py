"""Admin state, health, and what must never reach the logs."""

from __future__ import annotations

import json
import logging
from pathlib import Path
from typing import Callable

import pytest

from app import audio, scheduler
from app.config import Settings
from app.util import mask

from .conftest import (ADMIN, ADMIN_KEY, PARENT2_PHONE, APP_SECRET, PARENT1_PHONE, NOW, VERIFY_TOKEN, WATCH, WATCH_KEY,
                       WA_TOKEN, Harness, firmware_image)
from .test_voice import pcm_wav


def test_healthz_needs_no_key(harness: Harness) -> None:
    response = harness.client.get("/healthz")
    assert (response.status_code, response.content) == (200, b'{"ok":1}')


def test_admin_state(harness: Harness) -> None:
    before = harness.client.get("/admin/state", headers=ADMIN).json()
    assert before["last_sync"] is None and before["bat"] is None
    harness.sync(bat=[3811, 64, 1], fw="1.2.3")
    harness.ctx.wa.tell_parents("waiting")
    state = harness.client.get("/admin/state", headers=ADMIN).json()
    assert state["last_sync"] == NOW and state["bat"] == [3811, 64, 1] and state["fw"] == "1.2.3"
    assert len(state["cfg_rev"]) == 8 and state["cfg_source"] == "sheet" and state["tz"] == "America/Los_Angeles"
    assert state["outbox_pending"] == 2 and state["email_pending"] == 0
    assert state["sheet_problems"] == [] and state["sheet_error"] == ""
    assert state["on"] == {"sheet": True, "email": True, "whatsapp": True, "whatsapp_webhook": True,
                           "ffmpeg": audio.ffmpeg_available(), "raqm": True}


def test_everything_off_still_syncs(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    h = make_harness(sheet_fixture="", resend_api_key="", email_to=(), wa_token="", wa_phone_id="",
                     wa_app_secret="", wa_verify_token="", parents={})
    out = h.sync(seq=0, ev=[[NOW, "dl", 1, 0, [h.ids()["Homework"]]]])
    assert out["ack"] == 1 and "cfg" in out and "words" in out
    scheduler.tick(h.ctx)
    assert h.net.requests == []
    state = h.client.get("/admin/state", headers=ADMIN).json()
    assert state["on"]["sheet"] is False and state["on"]["email"] is False and state["on"]["whatsapp"] is False
    assert state["cfg_source"] == "defaults" and state["outbox_pending"] == 2


def test_settings_from_env_defaults_and_cleaning() -> None:
    s = Settings.from_env({"WATCH_KEY": " k ", "PARENT1_PHONE": "+1 (415) 555-0101", "EMAIL_TO": "a@x.com, b@x.com"})
    assert s.watch_key == "k" and s.parents == {1: "14155550101"} and s.email_to == ("a@x.com", "b@x.com")
    assert s.email_from == "Family watch <onboarding@resend.dev>" and s.tz_name == "America/Los_Angeles"
    assert s.wa_template == "watch_message_waiting" and s.wa_template_lang == "en_US"
    assert str(s.data_dir) == "data"
    assert not s.sheet_enabled and not s.email_enabled and not s.wa_enabled
    assert s.parent_of("14155550101") == 1 and s.parent_of("+14155550101") == 1 and s.parent_of("1415") is None


def test_masking() -> None:
    assert mask("14155550101") == "*********01"
    assert mask("") == "" and mask(None) == "" and mask("7") == "7"


def test_keys_tokens_and_phone_numbers_never_reach_the_logs(harness: Harness, caplog: pytest.LogCaptureFixture,
                                                           monkeypatch: pytest.MonkeyPatch) -> None:
    def fake_convert(src: Path, dst: Path) -> tuple[audio.WavInfo, bool]:
        dst.write_bytes(b"RIFF")
        return audio.WavInfo(0x11, 1, 16000, 4, 2.0, 4), False

    monkeypatch.setattr(audio, "to_watch_wav", fake_convert)
    monkeypatch.setattr(audio, "to_ogg_opus", lambda src, dst: dst.write_bytes(b"OggS"))
    harness.net.media["m1"] = b"OggS"
    c = harness.client
    with caplog.at_level(logging.DEBUG):
        c.get("/wa/webhook", params={"hub.mode": "subscribe", "hub.verify_token": VERIFY_TOKEN, "hub.challenge": "9"})
        c.get("/wa/webhook", params={"hub.mode": "subscribe", "hub.verify_token": "nope", "hub.challenge": "9"})
        c.post("/v1/sync", headers={"X-Watch-Key": "a-wrong-key"}, content="{}")
        harness.sync(seq=0, ev=[[NOW, "tkt", harness.ids()["Ice cream trip"], 15]])
        harness.parent_writes(PARENT1_PHONE, "audio", "m1")
        harness.parent_writes("14155559999")
        harness.net.wa_fail = [(400, 131047), (400, 131026)]
        harness.ctx.wa.tell_parents("hello")
        c.post("/v1/voice?to=2&s=1", headers=WATCH, content=pcm_wav(0.2))
        c.post("/v1/fw/watch-206?ver=1.0.1", headers=ADMIN, content=firmware_image("1.0.1"))
        c.post("/admin/sheet/check", headers=ADMIN)
        c.post("/admin/summary?send=1", headers=ADMIN)
        scheduler.tick(harness.ctx)
    logged = caplog.text
    assert "POST /v1/sync 200" in logged and "GET /wa/webhook 200" in logged  # there is an access log
    for secret in (WATCH_KEY, ADMIN_KEY, WA_TOKEN, APP_SECRET, VERIFY_TOKEN, "a-wrong-key", "resend-key-for-tests",
                   PARENT1_PHONE, PARENT2_PHONE, "14155559999", "hub.verify_token", "lookaside"):
        assert secret not in logged, secret


def test_oversized_bodies_are_refused(harness: Harness) -> None:
    big = json.dumps({"v": 1, "dev": "watch-206", "pad": "x" * 1_100_000})
    assert harness.client.post("/v1/sync", headers=WATCH, content=big).status_code == 413


def test_old_audio_is_deleted_after_it_did_its_job(harness: Harness, tmp_path: Path) -> None:
    db = harness.ctx.db
    files = [tmp_path / name for name in ("1.wav", "2.wav", "9.wav", "9.ogg")]
    for file in files:
        file.write_bytes(b"audio")
    old = NOW - 40 * 86400
    db.execute("INSERT INTO message (parent, t, s, n, path) VALUES (1, ?, 3, 5, ?)", (old, str(files[0])))
    db.execute("INSERT INTO message (parent, t, s, n, path) VALUES (2, ?, 3, 5, ?)", (old, str(files[1])))
    db.execute("INSERT INTO outbox (parent, kind, path, created_at, state) VALUES (1, 'audio', ?, ?, 'sent')",
               (str(files[3]), old))
    harness.sync(msg=1)  # the watch holds message 1, not yet message 2
    scheduler.tick(harness.ctx)
    assert [f.exists() for f in files] == [False, True, False, False]
    assert [m["id"] for m in harness.sync(msg=1)["msgs"]] == [2]
