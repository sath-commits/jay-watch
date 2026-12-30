"""WhatsApp: urgent events, the 24 hour window, the webhook."""

from __future__ import annotations

import json
import logging
import subprocess
from pathlib import Path
from typing import Callable

import pytest

from app import audio
from app.whatsapp import GRAPH_VERSION, TEMPLATE_BODY, TEXT_ONLY_VOICE, TEXT_VOICE_OK

from .conftest import (ADMIN, PARENT2_PHONE, PARENT1_PHONE, NOW, PHONE_ID, VERIFY_TOKEN, WATCH, WA_TOKEN, Harness,
                       wa_payload)

HOUR = 3600
STRANGER = "14155559999"


def open_windows(h: Harness) -> None:
    """Both parents wrote just now, so free-form messages may go out."""
    for parent in (1, 2):
        h.ctx.db.execute("UPDATE parent SET last_inbound_at=? WHERE id=?", (h.clock.now, parent))


def outbox(h: Harness) -> list[tuple[int, str, str]]:
    return [(r["parent"], r["kind"], r["state"]) for r in h.ctx.db.query("SELECT * FROM outbox ORDER BY id")]


# ---- urgent events ----------------------------------------------------------

def test_a_ticket_event_messages_both_parents(harness: Harness) -> None:
    open_windows(harness)
    ids = harness.ids()
    harness.sync(seq=0, ev=[[NOW - 20, "pn", -5, 2, 3], [NOW - 20, "tkt", ids["20 min YouTube"], 5]])
    for phone in (PARENT1_PHONE, PARENT2_PHONE):
        assert harness.net.wa_texts(phone) == [
            'Your child bought a prize: "20 min YouTube" for 5 peanuts. It is on the watch, ready to show you.']
    request = [r for r in harness.net.requests if r.url.path.endswith("/messages")][0]
    assert request.url.path == f"/{GRAPH_VERSION}/{PHONE_ID}/messages"
    assert request.headers["authorization"] == f"Bearer {WA_TOKEN}"
    assert harness.net.wa_sent[0]["messaging_product"] == "whatsapp"

    harness.sync(seq=0, ev=[[NOW - 20, "pn", -5, 2, 3], [NOW - 20, "tkt", ids["20 min YouTube"], 5]])
    assert len(harness.net.wa_sent) == 2  # a repeated event does not message again


def test_a_deadline_event_names_the_open_must_dos_for_both_parents(harness: Harness) -> None:
    open_windows(harness)
    ids = harness.ids()
    open_ids = [ids["Homework"], ids["Put toys away"]]
    harness.sync(seq=40, ev=[[NOW - 5, "dl", 2, 0, open_ids]])
    expected = "The must-do deadline (6:30 PM) has passed. Still open: Homework, Put toys away."
    assert harness.net.wa_texts(PARENT1_PHONE) == [expected]
    assert harness.net.wa_texts(PARENT2_PHONE) == [expected]


def test_late_and_unknown_urgent_events_are_still_worded_clearly(harness: Harness) -> None:
    open_windows(harness)
    harness.sync(seq=0, ev=[[NOW - 3 * HOUR, "tkt", 9, 1], [NOW - 2 * HOUR, "dl", 3]])
    texts = harness.net.wa_texts(PARENT1_PHONE)
    assert texts[0] == ("Your child bought a prize: a prize that is no longer in the Sheet for 1 peanut. "
                        "It is on the watch, ready to show you. (Bought 12:00 PM.)")
    assert texts[1] == "The must-do deadline (6:30 PM) has passed with 3 must-dos still open. (As of 1:00 PM.)"


def test_the_sync_answers_before_whatsapp_is_called(harness: Harness, monkeypatch: pytest.MonkeyPatch) -> None:
    """The urgent send is a background task: a failing WhatsApp cannot fail the sync."""
    open_windows(harness)
    monkeypatch.setattr(harness.ctx.wa, "flush", lambda parent: (_ for _ in ()).throw(RuntimeError("down")))
    with pytest.raises(RuntimeError):  # the test client surfaces the background error after the response
        harness.sync(seq=0, ev=[[NOW, "tkt", harness.ids()["Ice cream trip"], 15]])
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM event")["n"] == 1
    assert outbox(harness) == [(1, "text", "queued"), (2, "text", "queued")]


# ---- the 24 hour window -----------------------------------------------------

def test_inside_the_window_messages_go_out_directly(harness: Harness) -> None:
    harness.ctx.db.execute("UPDATE parent SET last_inbound_at=? WHERE id=1", (NOW - 23 * HOUR,))
    harness.ctx.wa.enqueue_text(1, "hello")
    harness.ctx.wa.flush(1)
    assert harness.net.wa_texts(PARENT1_PHONE) == ["hello"]
    assert harness.net.wa_of_type("template") == []
    assert outbox(harness) == [(1, "text", "sent")]


def test_outside_the_window_the_template_goes_out_and_the_message_waits(harness: Harness) -> None:
    harness.ctx.db.execute("UPDATE parent SET last_inbound_at=? WHERE id=1", (NOW - 23 * HOUR - 56 * 60,))
    harness.ctx.wa.tell_parents("first")  # Dad: 23 h 56 min since his last message. Mom: never wrote
    assert harness.net.wa_texts() == []
    templates = harness.net.wa_of_type("template")
    assert [t["to"] for t in templates] == [PARENT1_PHONE, PARENT2_PHONE]
    assert templates[0]["template"] == {"name": "watch_message_waiting", "language": {"code": "en_US"}}
    assert outbox(harness) == [(1, "text", "queued"), (2, "text", "queued")]
    assert harness.client.get("/admin/state", headers=ADMIN).json()["outbox_pending"] == 2


def test_the_template_is_sent_at_most_once_per_six_hours_per_parent(harness: Harness) -> None:
    wa = harness.ctx.wa
    wa.tell_parents("one")
    assert len(harness.net.wa_of_type("template")) == 2
    harness.clock.advance(5 * HOUR + 59 * 60)
    wa.tell_parents("two")
    assert len(harness.net.wa_of_type("template")) == 2  # still inside six hours: no second ask
    harness.clock.advance(2 * 60)
    wa.tell_parents("three")
    assert [t["to"] for t in harness.net.wa_of_type("template")] == [PARENT1_PHONE, PARENT2_PHONE, PARENT1_PHONE, PARENT2_PHONE]
    assert harness.net.wa_texts() == []
    assert len(outbox(harness)) == 6


def test_a_reply_flushes_that_parents_queue_in_order(harness: Harness) -> None:
    wa = harness.ctx.wa
    wa.tell_parents("one")
    harness.clock.advance(60)
    wa.tell_parents("two")
    harness.clock.advance(60)
    assert harness.parent_writes(PARENT2_PHONE).status_code == 200
    assert harness.net.wa_texts(PARENT2_PHONE) == ["one", "two", TEXT_ONLY_VOICE]  # oldest first, then the answer
    assert harness.net.wa_texts(PARENT1_PHONE) == []  # Dad has not replied: his queue still waits
    assert outbox(harness) == [(1, "text", "queued"), (2, "text", "sent"), (1, "text", "queued"),
                               (2, "text", "sent"), (2, "text", "sent")]
    wa.tell_parents("three")  # Mom's window is open now
    assert harness.net.wa_texts(PARENT2_PHONE)[-1] == "three"
    assert len(harness.net.wa_of_type("template")) == 2


def test_a_message_that_waited_long_says_since_when(harness: Harness) -> None:
    harness.ctx.wa.tell_parents("The must-do deadline has passed.")
    harness.clock.advance(3 * HOUR)
    harness.parent_writes(PARENT1_PHONE)
    assert harness.net.wa_texts(PARENT1_PHONE)[0] == ("The must-do deadline has passed.\n"
                                                   "(This was waiting since Wed 3:00 PM.)")


def test_a_reengagement_error_queues_and_falls_back_to_the_template(harness: Harness) -> None:
    open_windows(harness)  # we believe the window is open, WhatsApp disagrees
    harness.net.wa_fail = [(400, 131047)]
    harness.ctx.wa.enqueue_text(1, "hello")
    harness.ctx.wa.enqueue_text(1, "again")
    harness.ctx.wa.flush(1)
    assert [m["type"] for m in harness.net.wa_sent] == ["text", "template"]
    assert outbox(harness) == [(1, "text", "queued"), (1, "text", "queued")]
    assert not harness.ctx.wa.window_open(1)
    harness.clock.advance(120)
    harness.parent_writes(PARENT1_PHONE)
    assert harness.net.wa_texts(PARENT1_PHONE) == ["hello", "hello", "again", TEXT_ONLY_VOICE]


def test_a_delivery_failure_reported_later_requeues_the_message(harness: Harness) -> None:
    open_windows(harness)
    harness.ctx.wa.enqueue_text(2, "hello")
    harness.ctx.wa.flush(2)
    wamid = harness.ctx.db.one("SELECT wamid FROM outbox")["wamid"]
    status = {"object": "whatsapp_business_account", "entry": [{"id": "waba", "changes": [{"field": "messages", "value": {
        "messaging_product": "whatsapp", "metadata": {"phone_number_id": PHONE_ID},
        "statuses": [{"id": wamid, "status": "failed", "recipient_id": PARENT2_PHONE,
                      "errors": [{"code": 131047, "title": "Re-engagement message"}]}]}}]}]}
    assert harness.webhook(status).status_code == 200
    assert outbox(harness) == [(2, "text", "queued")]
    assert [t["to"] for t in harness.net.wa_of_type("template")] == [PARENT2_PHONE]


def test_transient_errors_are_retried_with_a_pause_and_bad_messages_dropped(harness: Harness) -> None:
    open_windows(harness)
    wa = harness.ctx.wa
    harness.net.wa_fail = [(500, 131000)]
    wa.enqueue_text(1, "hello")
    wa.flush(1)
    assert outbox(harness) == [(1, "text", "queued")]
    wa.flush_due()  # too soon: the pause after a failure
    assert len(harness.net.wa_sent) == 1
    harness.clock.advance(121)
    wa.flush_due()
    assert harness.net.wa_texts(PARENT1_PHONE) == ["hello", "hello"] and outbox(harness) == [(1, "text", "sent")]

    harness.net.wa_fail = [(400, 131026)]  # not deliverable: drop it, keep going with the next one
    wa.enqueue_text(1, "lost")
    wa.enqueue_text(1, "kept")
    wa.flush(1)
    assert outbox(harness)[1:] == [(1, "text", "failed"), (1, "text", "sent")]


def test_without_whatsapp_env_messages_are_queued_and_the_sync_still_works(
        make_harness: Callable[..., Harness], caplog: pytest.LogCaptureFixture) -> None:
    h = make_harness(wa_token="", wa_phone_id="", wa_app_secret="", wa_verify_token="", parents={})
    with caplog.at_level(logging.INFO):
        out = h.sync(seq=0, ev=[[NOW, "tkt", h.ids()["Ice cream trip"], 15]])
    assert out["ack"] == 1
    assert h.net.to_host("graph.facebook.com") == []
    assert outbox(h) == [(1, "text", "queued"), (2, "text", "queued")]
    assert "whatsapp: not configured" in caplog.text
    state = h.client.get("/admin/state", headers=ADMIN).json()
    assert state["on"]["whatsapp"] is False and state["outbox_pending"] == 2
    assert h.client.post("/wa/webhook", content=b"{}").status_code == 403
    assert h.client.get("/wa/webhook", params={"hub.mode": "subscribe", "hub.verify_token": "",
                                               "hub.challenge": "1"}).status_code == 403


# ---- the webhook ------------------------------------------------------------

def test_webhook_verification_handshake(harness: Harness) -> None:
    ok = harness.client.get("/wa/webhook", params={"hub.mode": "subscribe", "hub.verify_token": VERIFY_TOKEN,
                                                   "hub.challenge": "1158201444"})
    assert (ok.status_code, ok.text) == (200, "1158201444")
    assert ok.headers["content-type"].startswith("text/plain")
    for params in ({"hub.mode": "subscribe", "hub.verify_token": "wrong", "hub.challenge": "1"},
                   {"hub.mode": "other", "hub.verify_token": VERIFY_TOKEN, "hub.challenge": "1"}, {}):
        assert harness.client.get("/wa/webhook", params=params).status_code == 403


def test_webhook_needs_a_valid_signature(harness: Harness) -> None:
    payload = wa_payload(PARENT1_PHONE)
    assert harness.webhook(payload, signature="sha256=" + "0" * 64).status_code == 403
    assert harness.webhook(payload, signature="").status_code == 403
    assert harness.client.post("/wa/webhook", content=json.dumps(payload)).status_code == 403
    assert harness.net.wa_sent == [] and not harness.ctx.wa.window_open(1)
    assert harness.webhook(payload).status_code == 200
    assert harness.ctx.wa.window_open(1)


def test_only_the_two_parents_are_accepted_and_others_are_logged_masked(
        harness: Harness, caplog: pytest.LogCaptureFixture) -> None:
    harness.net.media["m1"] = b"ogg"
    with caplog.at_level(logging.INFO):
        assert harness.webhook(wa_payload(STRANGER, "audio", "m1")).status_code == 200
    assert harness.net.to_host("graph.facebook.com") == []  # no download, no reply
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM message")["n"] == 0
    assert "ignored a message from *********99" in caplog.text
    assert STRANGER not in caplog.text


def test_a_text_gets_the_voice_notes_only_answer_and_reopens_the_window(harness: Harness) -> None:
    assert not harness.ctx.wa.window_open(1)
    harness.parent_writes(PARENT1_PHONE)
    assert harness.net.wa_texts(PARENT1_PHONE) == [TEXT_ONLY_VOICE]
    assert harness.ctx.wa.window_open(1) and not harness.ctx.wa.window_open(2)
    row = harness.ctx.db.one("SELECT last_inbound_at FROM parent WHERE id=1")
    assert row["last_inbound_at"] == NOW


def test_a_voice_note_becomes_the_watchs_next_message(harness: Harness, monkeypatch: pytest.MonkeyPatch) -> None:
    """With ffmpeg mocked: download in two steps, convert, store, confirm, serve to the watch."""
    harness.net.media["media-77"] = b"OggS-voice-note"
    seen: dict[str, bytes] = {}

    def fake_convert(src: Path, dst: Path) -> tuple[audio.WavInfo, bool]:
        seen["source"] = src.read_bytes()
        dst.write_bytes(b"RIFF-fake-adpcm")
        return audio.WavInfo(audio.WAVE_IMA_ADPCM, 1, 16000, 4, 7.6, 15), False

    monkeypatch.setattr(audio, "to_watch_wav", fake_convert)
    assert harness.parent_writes(PARENT2_PHONE, "audio", "media-77").status_code == 200

    graph = [r for r in harness.net.requests if r.method == "GET"]
    assert [r.url.host for r in graph] == ["graph.facebook.com", "lookaside.fbsbx.com"]
    assert graph[0].url.path == f"/{GRAPH_VERSION}/media-77"
    assert all(r.headers["authorization"] == f"Bearer {WA_TOKEN}" for r in graph)
    assert seen["source"] == b"OggS-voice-note"
    assert harness.net.wa_texts(PARENT2_PHONE) == [TEXT_VOICE_OK]
    assert TEXT_VOICE_OK == "Sent to your child's watch. It arrives at the next sync."

    out = harness.sync(msg=0)
    assert out["msgs"] == [{"id": 1, "from": 2, "t": NOW, "s": 8, "n": 15}]
    got = harness.client.get("/v1/msg/1", headers=WATCH)
    assert (got.status_code, got.content, got.headers["content-type"]) == (200, b"RIFF-fake-adpcm", "audio/wav")
    assert harness.client.get("/v1/msg/2", headers=WATCH).status_code == 404

    harness.net.media["media-78"] = b"OggS-second"
    harness.parent_writes(PARENT1_PHONE, "audio", "media-78")
    assert [(m["id"], m["from"]) for m in harness.sync(msg=1)["msgs"]] == [(2, 1)]


def test_a_webhook_delivered_twice_is_handled_once(harness: Harness, monkeypatch: pytest.MonkeyPatch) -> None:
    harness.net.media["m1"] = b"OggS"
    monkeypatch.setattr(audio, "to_watch_wav", lambda src, dst: (
        dst.write_bytes(b"RIFF"), (audio.WavInfo(0x11, 1, 16000, 4, 2.0, 4), False))[1])
    for _ in range(2):
        harness.parent_writes(PARENT1_PHONE, "audio", "m1", wamid="wamid.same")
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM message")["n"] == 1
    assert harness.net.wa_texts(PARENT1_PHONE) == [TEXT_VOICE_OK]


def test_a_voice_note_that_cannot_be_converted_is_reported_to_the_parent(harness: Harness,
                                                                       monkeypatch: pytest.MonkeyPatch) -> None:
    harness.net.media["m1"] = b"not audio"

    def broken(src: Path, dst: Path) -> tuple[audio.WavInfo, bool]:
        raise audio.AudioError("ffmpeg failed")

    monkeypatch.setattr(audio, "to_watch_wav", broken)
    harness.parent_writes(PARENT1_PHONE, "audio", "m1")
    assert harness.net.wa_texts(PARENT1_PHONE) == ["Sorry, that voice note could not be prepared for the watch. "
                                                "Please send it again."]
    assert harness.sync()["msgs"] == []
    assert list((harness.ctx.wa.msg_dir).glob("*")) == []  # nothing half-made is left behind


def test_a_reaction_reopens_the_window_but_gets_no_answer(harness: Harness) -> None:
    harness.ctx.wa.tell_parents("waiting")
    payload = wa_payload(PARENT1_PHONE)
    message = payload["entry"][0]["changes"][0]["value"]["messages"][0]
    message.update(type="reaction", reaction={"message_id": "wamid.x", "emoji": "\U0001F44D"})
    del message["text"]
    harness.webhook(payload)
    assert harness.net.wa_texts(PARENT1_PHONE) == ["waiting"]


def test_messages_for_another_number_of_the_account_are_ignored(harness: Harness) -> None:
    harness.webhook(wa_payload(PARENT1_PHONE, phone_id="999"))
    assert harness.net.wa_sent == [] and not harness.ctx.wa.window_open(1)


@pytest.mark.skipif(not audio.ffmpeg_available(), reason="ffmpeg is not installed")
def test_a_real_voice_note_through_real_ffmpeg(harness: Harness, tmp_path: Path) -> None:
    note = tmp_path / "note.ogg"
    subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                    "sine=frequency=440:duration=3", "-c:a", "libopus", "-b:a", "24k", str(note)], check=True)
    harness.net.media["m-real"] = note.read_bytes()
    harness.parent_writes(PARENT2_PHONE, "audio", "m-real")
    assert harness.net.wa_texts(PARENT2_PHONE) == [TEXT_VOICE_OK]
    (message,) = harness.sync()["msgs"]
    assert (message["id"], message["from"], message["s"]) == (1, 2, 3)
    wav = harness.client.get("/v1/msg/1", headers=WATCH).content
    assert len(wav) == message["n"]
    info = audio.wav_info(wav)
    assert (info.format, info.channels, info.rate) == (audio.WAVE_IMA_ADPCM, 1, 16000)
    assert 2.9 < info.seconds < 3.2


def test_template_text_is_the_one_the_script_submits() -> None:
    import importlib.util

    script = Path(__file__).resolve().parent.parent / "scripts" / "create_wa_template.py"
    spec = importlib.util.spec_from_file_location("create_wa_template", script)
    assert spec and spec.loader
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    assert module.TEMPLATE_BODY == TEMPLATE_BODY == "Your child's watch has a message for you. Reply to this chat to receive it."
    payload = module.template_payload("watch_message_waiting", "en_US")
    assert payload == {"name": "watch_message_waiting", "language": "en_US", "category": "UTILITY",
                       "components": [{"type": "BODY", "text": TEMPLATE_BODY}]}


# ---- linking the account, and the page Meta wants ---------------------------

def test_only_the_account_that_holds_the_number_is_linked(harness: Harness, caplog: pytest.LogCaptureFixture) -> None:
    def linked() -> list[str]:
        return [r.url.path for r in harness.net.requests if r.url.path.endswith("/subscribed_apps")]

    with caplog.at_level(logging.INFO):
        assert not harness.ctx.wa.link_account()  # a token that names no account
        harness.net.wa_scopes = [{"scope": "whatsapp_business_management", "target_ids": ["111", "222"]},
                                 {"scope": "whatsapp_business_messaging", "target_ids": ["222"]},
                                 {"scope": "pages_show_list", "target_ids": ["333"]}]
        harness.net.wa_numbers = {"111": ["999"], "222": [PHONE_ID]}
        assert harness.ctx.wa.link_account()
    assert linked() == [f"/{GRAPH_VERSION}/222/subscribed_apps"]
    assert WA_TOKEN not in caplog.text


def test_the_account_can_be_given_by_hand(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(wa_business_id="222")
    h.net.wa_numbers = {"222": [PHONE_ID]}
    assert h.ctx.wa.link_account()


def test_linking_never_stops_the_server(harness: Harness) -> None:
    harness.net.wa_scopes = [{"scope": "whatsapp_business_management", "target_ids": ["404"]}]
    assert not harness.ctx.wa.link_account()  # the fake net raises KeyError for an unknown account


def test_the_privacy_page_is_public_and_names_nobody(harness: Harness) -> None:
    r = harness.client.get("/privacy")
    assert r.status_code == 200 and "text/html" in r.headers["content-type"]
    assert 'id="delete"' in r.text
    for private in ("Your child", "your child", PARENT1_PHONE, PARENT2_PHONE):
        assert private not in r.text
