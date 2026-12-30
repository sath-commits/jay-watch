"""POST /v1/sync against docs/protocol.md."""

from __future__ import annotations

import json
from datetime import datetime, timezone
from typing import Callable

from .conftest import ADMIN, NOW, STARTING_FIXTURE, WATCH, Harness, at


def test_auth_wrong_or_missing_key_is_401_with_an_empty_body(harness: Harness) -> None:
    c = harness.client
    body = json.dumps({"v": 1, "dev": "watch-206"})
    for headers in ({}, {"X-Watch-Key": "wrong"}, {"X-Admin-Key": "admin-key-for-tests"}, {"X-Watch-Key": ""}):
        for method, path in (("POST", "/v1/sync"), ("GET", "/v1/word/ta-000000.a8"), ("GET", "/v1/msg/1"),
                             ("POST", "/v1/voice?to=1&s=1"), ("GET", "/v1/fw/watch-206/1.0.0.bin")):
            r = c.request(method, path, headers=headers, content=body)
            assert (r.status_code, r.content) == (401, b""), (method, path, headers)
    for headers in ({}, {"X-Admin-Key": "wrong"}, WATCH):
        for method, path in (("GET", "/admin/state"), ("POST", "/admin/sheet/check"), ("POST", "/admin/summary"),
                             ("POST", "/v1/fw/watch-206?ver=1.0.1")):
            r = c.request(method, path, headers=headers, content=b"x")
            assert (r.status_code, r.content) == (401, b""), (method, path, headers)
    assert c.get("/healthz").json() == {"ok": 1}
    assert c.get("/admin/state", headers=ADMIN).status_code == 200


def test_unset_keys_refuse_everything(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(watch_key="", admin_key="")
    assert h.client.post("/v1/sync", headers={"X-Watch-Key": ""}, content="{}").status_code == 401
    assert h.client.get("/admin/state", headers={"X-Admin-Key": ""}).status_code == 401


def test_full_round_trip_with_the_starting_rows(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(sheet_fixture=str(STARTING_FIXTURE))
    response = h.client.post("/v1/sync", headers=WATCH, content=json.dumps({
        "v": 1, "dev": "watch-206", "fw": "1.0.0", "t": NOW - 3, "cfg": "", "words": "", "msg": 0,
        "bat": [3920, 71, 0], "seq": 0, "ev": []}))
    assert response.status_code == 200
    assert response.headers["content-type"] == "application/json"
    assert b": " not in response.content and b", " not in response.content.split(b'"cfg"')[0]  # compact JSON
    out = response.json()
    assert list(out) == ["now", "off", "dst", "ack", "cfg", "words", "msgs"]
    assert out["now"] == NOW
    assert out["off"] == -28800  # Los Angeles in December
    spring = int(datetime(2027, 3, 14, 10, 0, tzinfo=timezone.utc).timestamp())
    assert out["dst"] == [spring, -25200]
    assert out["ack"] == 0
    assert out["msgs"] == []

    cfg = out["cfg"]
    assert list(cfg) == ["rev", "act", "rew", "tt", "cd", "set"]
    assert len(cfg["rev"]) == 8
    assert [(a["n"], a["g"], a["k"], a["m"], a["d"], a["at"], a["wk"]) for a in cfg["act"]] == [
        ("Homework", 0, 0, 0, 127, -1, 0), ("Read a few pages", 0, 0, 0, 127, -1, 0),
        ("Put toys away", 0, 0, 0, 127, -1, 0), ("Put shoes away", 0, 0, 0, 127, -1, 0),
        ("Piano", 1, 1, 20, 127, -1, 0), ("Drawing", 1, 1, 15, 127, -1, 0), ("Math", 1, 1, 15, 127, -1, 0),
        ("Clothes in the washer", 1, 0, 0, 127, -1, 0), ("Set the table", 1, 0, 0, 127, -1, 0), ("Reading", 2, 1, 20, 127, -1, 0)]
    assert all(list(a) == ["id", "n", "g", "k", "m", "d", "at", "wk"] and 1 <= a["id"] <= 65535 for a in cfg["act"])
    assert [(r["n"], r["p"], r["we"], r["mx"], r["fx"]) for r in cfg["rew"]] == [
        ("20 min YouTube", 20, 0, 0, 0), ("Stay up 15 min later", 15, 1, 0, 0), ("Friday movie pick", 40, 0, 0, 0),
        ("Ice cream trip", 60, 0, 0, 0), ("10 more minutes of games", 10, 0, 0, 10),
        ("A small toy", 50, 0, 0, 0), ("Trip to the playground", 30, 0, 0, 0),
        ("Family game night", 30, 1, 0, 0), ("Playdate with a friend", 50, 1, 0, 0),
        ("Bake cookies together", 40, 0, 0, 0)]
    assert all(list(r) == ["id", "n", "p", "we", "mx", "fx"] for r in cfg["rew"])
    assert cfg["tt"] == [] and cfg["cd"] == []
    assert cfg["set"] == {"qs": [-1, -1], "qsd": 31, "qb": [-1, -1], "wake": -1, "bed": -1, "dl": -1,
                          "rest": 1, "bri": 1, "scr": 5, "snk": 10, "mth": 0}

    words = out["words"]
    assert words["day"] == "2026-12-16" and [w["l"] for w in words["w"]] == ["ta", "en"]
    tamil, english = words["w"]
    assert list(tamil) == ["l", "w", "r", "img", "iw", "ih", "o", "a"]
    assert list(english) == ["l", "w", "o", "a"]
    for w in words["w"]:
        assert len(w["o"]) == 3 and len(set(w["o"])) == 3 and w["a"] in (0, 1, 2)

    # The picture the words name is there, in the same session.
    picture = h.client.get(f"/v1/word/{tamil['img']}", headers=WATCH)
    assert picture.status_code == 200 and picture.content[:2] == b"W8"
    assert len(picture.content) == 8 + tamil["iw"] * tamil["ih"]

    state = h.client.get("/admin/state", headers=ADMIN).json()
    assert state["last_sync"] == NOW and state["bat"] == [3920, 71, 0] and state["fw"] == "1.0.0"
    assert state["cfg_rev"] == cfg["rev"] and state["dev"] == "watch-206"


def test_cfg_and_words_are_left_out_when_unchanged(harness: Harness) -> None:
    first = harness.sync()
    second = harness.sync(cfg=first["cfg"]["rev"], words=first["words"]["day"])
    assert list(second) == ["now", "off", "dst", "ack", "msgs"]
    assert "cfg" in harness.sync(cfg="deadbeef", words=first["words"]["day"])
    assert "words" in harness.sync(cfg=first["cfg"]["rev"], words="2026-12-15")
    harness.clock.now = at(2026, 12, 17, 0, 0, 5)  # a new local day: new words, same config
    third = harness.sync(cfg=first["cfg"]["rev"], words=first["words"]["day"])
    assert third["words"]["day"] == "2026-12-17" and "cfg" not in third


def test_events_are_stored_once_and_acked(harness: Harness) -> None:
    events = [[NOW - 600, "done", 101, 0, 0], [NOW - 500, "pn", 1, 4, 1], [NOW - 400, "stp", 812, 9]]
    assert harness.sync(seq=1289, ev=events)["ack"] == 1292
    rows = harness.ctx.db.query("SELECT seq, t, kind, a, b, c FROM event ORDER BY seq")
    assert [tuple(r) for r in rows] == [(1289, NOW - 600, "done", 101, 0, "0"), (1290, NOW - 500, "pn", 1, 4, "1"),
                                        (1291, NOW - 400, "stp", 812, 9, "0")]  # missing trailing numbers are 0

    # The answer was lost: the watch sends the same events again, plus one more.
    again = events + [[NOW - 300, "undo", 101]]
    assert harness.sync(seq=1289, ev=again)["ack"] == 1293
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM event")["n"] == 4
    # A pure repeat changes nothing; ack never goes below what is stored.
    assert harness.sync(seq=1289, ev=events)["ack"] == 1293
    assert harness.sync(seq=1293, ev=[])["ack"] == 1293
    assert harness.sync(seq=1290, ev=[])["ack"] == 1293
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM event")["n"] == 4
    # A gap (the watch dropped events it could not keep) is accepted.
    assert harness.sync(seq=1300, ev=[[NOW, "snk", 120]])["ack"] == 1301


def test_dl_event_keeps_its_list_and_odd_events_are_acked_not_refused(harness: Harness) -> None:
    out = harness.sync(seq=5, ev=[[NOW, "dl", 2, 0, [101, 102]], "garbage", [NOW, "zzz", 1, 2, 3, 4, 5]])
    assert out["ack"] == 8
    rows = harness.ctx.db.query("SELECT kind, c FROM event ORDER BY seq")
    assert [(r["kind"], r["c"]) for r in rows] == [("dl", "[101,102]"), ("?", '"garbage"'), ("zzz", "3")]


def test_battery_note_goes_to_the_log_on_one_line(harness: Harness, caplog) -> None:  # type: ignore[no-untyped-def]
    with caplog.at_level("INFO"):
        harness.sync(pw="90 min 98-91%\nby wifi")
        harness.sync(pw="x" * 500)
        harness.sync(pw=["not", "text"])
        harness.sync()
    assert [r.getMessage() for r in caplog.records if r.getMessage().startswith("power:")] == [
        "power: watch-206 90 min 98-91% by wifi", "power: watch-206 " + "x" * 200]


def test_numbering_that_starts_over_after_an_erase_loses_nothing(harness: Harness) -> None:
    assert harness.sync(seq=0, ev=[[NOW - 900, "done", 1], [NOW - 800, "done", 2]])["ack"] == 2
    # The watch was erased over USB: its log starts at 0 again with different events.
    assert harness.sync(seq=0, ev=[[NOW - 100, "done", 3]])["ack"] == 1
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM event")["n"] == 3
    assert harness.sync(seq=0, ev=[[NOW - 100, "done", 3]])["ack"] == 1  # and repeats are still ignored
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM event")["n"] == 3


def test_bad_requests_are_400_with_an_empty_body(harness: Harness) -> None:
    for content in ("not json", "[]", json.dumps({"v": 2, "dev": "watch-206"}), json.dumps({"v": 1}),
                    json.dumps({"v": 1, "dev": "watch-206", "ev": "x"})):
        r = harness.client.post("/v1/sync", headers=WATCH, content=content)
        assert (r.status_code, r.content) == (400, b"")
    minimal = harness.client.post("/v1/sync", headers=WATCH, content=json.dumps({"v": 1, "dev": "watch-206"}))
    assert minimal.status_code == 200 and minimal.json()["ack"] == 0


def test_time_zone_from_the_sheet_and_no_dst_where_there_is_none(tmp_path, make_harness: Callable[..., Harness]) -> None:
    tabs = json.loads(STARTING_FIXTURE.read_text())
    tabs["Settings"][-1] = ["Time zone", "Asia/Kolkata"]
    fixture = tmp_path / "sheet.json"
    fixture.write_text(json.dumps(tabs))
    h = make_harness(sheet_fixture=str(fixture), tz_name="America/Los_Angeles")
    out = h.sync()
    assert out["off"] == 19800 and "dst" not in out
    assert out["words"]["day"] == "2026-12-17"  # already tomorrow in India
    assert list(out) == ["now", "off", "ack", "cfg", "words", "msgs"]


def test_dst_is_the_exact_second_of_the_next_change(harness: Harness) -> None:
    harness.clock.now = at(2027, 3, 14, 1, 59, 59)  # one second before the spring change
    out = harness.sync()
    assert out["off"] == -28800 and out["dst"] == [harness.clock.now + 1, -25200]
    harness.clock.advance(1)
    out = harness.sync()
    fall = int(datetime(2027, 11, 7, 9, 0, tzinfo=timezone.utc).timestamp())
    assert out["off"] == -25200 and out["dst"] == [fall, -28800]


def test_pending_messages_oldest_first_at_most_five(harness: Harness) -> None:
    for i in range(7):
        harness.ctx.db.execute("INSERT INTO message (parent, t, s, n, path) VALUES (?, ?, ?, ?, ?)",
                               (1 + i % 2, NOW - 100 + i, 5 + i, 4000 + i, f"/nowhere/{i}.wav"))
    out = harness.sync(msg=0)
    assert [m["id"] for m in out["msgs"]] == [1, 2, 3, 4, 5]
    assert out["msgs"][0] == {"id": 1, "from": 1, "t": NOW - 100, "s": 5, "n": 4000}
    assert list(out["msgs"][0]) == ["id", "from", "t", "s", "n"]
    assert [m["id"] for m in harness.sync(msg=5)["msgs"]] == [6, 7]
    assert harness.sync(msg=7)["msgs"] == []


def test_message_ids_stay_above_what_the_watch_already_holds(harness: Harness) -> None:
    harness.sync(msg=17)  # this database never issued 17: it was replaced
    cur = harness.ctx.db.execute("INSERT INTO message (parent, t, s, n, path) VALUES (1, 0, 1, 1, 'x')")
    assert cur.lastrowid == 18
