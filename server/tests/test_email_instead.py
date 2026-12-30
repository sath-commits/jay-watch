"""What WhatsApp refuses goes to the parents by email."""

from __future__ import annotations

import base64
import logging
import sqlite3
from pathlib import Path
from typing import Callable

import pytest

from app import audio, scheduler
from app.db import DB
from app.whatsapp import TEXT_VOICE_OK

from .conftest import PHONE_ID, WATCH, Harness
from .test_voice import needs_ffmpeg, pcm_wav
from .test_whatsapp import open_windows, outbox

LOCKED = 131031


def refuse(h: Harness, wamid: str) -> None:
    """WhatsApp took the message, then says it was not delivered."""
    assert h.webhook({"object": "whatsapp_business_account", "entry": [{"id": "waba", "changes": [{
        "field": "messages", "value": {
            "messaging_product": "whatsapp", "metadata": {"phone_number_id": PHONE_ID},
            "statuses": [{"id": wamid, "status": "failed", "errors": [{"code": LOCKED}]}]}}]}]}).status_code == 200


def refuse_all(h: Harness) -> None:
    for row in h.ctx.db.query("SELECT wamid FROM outbox WHERE state='sent'"):
        refuse(h, row["wamid"])


@needs_ffmpeg
def test_a_refused_voice_message_is_emailed_once_as_an_mp3(harness: Harness) -> None:
    open_windows(harness)
    assert harness.client.post("/v1/voice?to=1", headers=WATCH, content=pcm_wav(2.0)).status_code == 200
    scheduler.tick(harness.ctx)
    assert harness.net.emails == []  # WhatsApp has it, as far as anyone knows
    refuse_all(harness)
    scheduler.tick(harness.ctx)
    scheduler.tick(harness.ctx)
    [email] = harness.net.emails
    assert email["subject"] == "Your child sent Dad a voice message"
    [attached] = email["attachments"]
    assert attached["filename"] == "voice-message.mp3" and attached["content_type"] == "audio/mpeg"
    sound = harness.tmp_path / "got.mp3"
    sound.write_bytes(base64.b64decode(attached["content"]))
    audio.to_ogg_opus(sound, harness.tmp_path / "back.ogg")  # ffmpeg can read it
    assert outbox(harness) == [(1, "audio", "emailed")]

    harness.clock.now += 8 * 86400
    scheduler.cleanup(harness.ctx)
    assert not list((harness.tmp_path / "data").rglob("*.mp3"))


def test_an_alert_for_both_parents_is_one_email_and_confirmations_are_none(harness: Harness) -> None:
    open_windows(harness)
    wa = harness.ctx.wa
    wa.tell_parents("Ticket <1>")
    wa.enqueue_text(1, TEXT_VOICE_OK)
    wa.flush_all()
    refuse_all(harness)
    scheduler.tick(harness.ctx)
    [email] = harness.net.emails
    assert email["subject"] == "Ticket <1>" and email["html"].count("Ticket &lt;1&gt;") == 1
    assert "attachments" not in email
    assert outbox(harness)[-1] == (1, "text", "failed")


def test_a_message_whatsapp_cannot_take_goes_by_email_soon(harness: Harness) -> None:
    wa = harness.ctx.wa  # nobody wrote to the watch, so WhatsApp takes nothing
    wa.tell_parents("One")
    wa.enqueue_text(2, "Two")
    scheduler.tick(harness.ctx)
    assert harness.net.emails == []
    harness.clock.now += 60
    scheduler.tick(harness.ctx)
    [email] = harness.net.emails
    assert email["subject"] == "2 alerts from your child's watch"
    open_windows(harness)
    wa.flush_all()
    assert harness.net.wa_texts() == []  # not sent a second time


@needs_ffmpeg
def test_each_parent_gets_only_their_own_voice_messages(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(email_parent2="mom@example.com", email_parent1_voice="player@example.com")
    open_windows(h)
    for parent in (1, 2):
        assert h.client.post(f"/v1/voice?to={parent}", headers=WATCH, content=pcm_wav(1.0)).status_code == 200
    h.ctx.wa.tell_parents("An alert")
    h.ctx.mailer.enqueue("Weekly", "<p>x</p>")
    refuse_all(h)
    scheduler.tick(h.ctx)
    assert sorted((e["subject"], e["to"]) for e in h.net.emails) == [
        ("An alert", ["lead@example.com", "mom@example.com"]),
        ("Weekly", ["lead@example.com"]),
        ("Your child sent Dad a voice message", ["lead@example.com", "player@example.com"]),
        ("Your child sent Mom a voice message", ["mom@example.com"])]


def test_a_message_that_is_being_retried_waits_ten_minutes(harness: Harness) -> None:
    open_windows(harness)
    harness.net.wa_fail = [(500, 131000)] * 9
    harness.ctx.wa.enqueue_text(1, "One")
    for seconds, emails in ((0, 0), (300, 0), (301, 1)):
        harness.clock.now += seconds
        scheduler.tick(harness.ctx)
        assert len(harness.net.emails) == emails


def test_without_email_the_queue_is_left_alone(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(resend_api_key="")
    h.ctx.wa.enqueue_text(1, "One")
    h.clock.now += 3600
    scheduler.tick(h.ctx)
    assert outbox(h) == [(1, "text", "queued")]


def test_an_older_database_gets_the_new_column(tmp_path: Path) -> None:
    old = sqlite3.connect(tmp_path / "w.db")
    old.execute("CREATE TABLE email (id INTEGER PRIMARY KEY AUTOINCREMENT, created_at INTEGER NOT NULL, subject TEXT "
                "NOT NULL, html TEXT NOT NULL, state TEXT NOT NULL, attempts INTEGER NOT NULL DEFAULT 0, "
                "last_error TEXT, sent_at INTEGER)")
    old.execute("INSERT INTO email (created_at, subject, html, state) VALUES (1, 's', 'h', 'sent')")
    old.commit()
    old.close()
    for _ in range(2):  # and opening it again is fine
        db = DB(tmp_path / "w.db")
        row = db.one("SELECT attach, who FROM email")
        assert row is not None and row["attach"] == row["who"] == ""
        db.close()


def test_the_log_says_why_the_number_may_not_send(harness: Harness, caplog: pytest.LogCaptureFixture) -> None:
    harness.net.wa_health = {"can_send_message": "BLOCKED", "entities": [
        {"entity_type": "WABA", "id": "1", "can_send_message": "BLOCKED",
         "errors": [{"error_code": 141010, "error_description": "Locked", "possible_solution": "Ask"}]}]}
    with caplog.at_level(logging.INFO):
        harness.ctx.wa.log_health()
    assert "can send: BLOCKED" in caplog.text and "WABA is BLOCKED: 141010 Locked (Ask)" in caplog.text


@needs_ffmpeg
def test_with_no_whatsapp_at_all_everything_goes_by_email(make_harness: Callable[..., Harness]) -> None:
    """The simplest set-up: no Meta account, only an email key."""
    h = make_harness(wa_token="", wa_phone_id="")
    assert h.client.post("/v1/voice?to=1", headers=WATCH, content=pcm_wav(1.0)).status_code == 200
    h.ctx.wa.tell_parents("An alert")
    h.clock.now += 60
    scheduler.tick(h.ctx)
    assert sorted(e["subject"] for e in h.net.emails) == ["An alert", "Your child sent Dad a voice message"]
    [voice] = [e for e in h.net.emails if e.get("attachments")]
    assert "WhatsApp" not in voice["html"]
