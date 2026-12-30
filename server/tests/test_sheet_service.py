"""Reading the Sheet at sync time: last good version, problem emails, cache, Google."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any, Callable

from .conftest import ADMIN, FULL_FIXTURE, STARTING_FIXTURE, Harness

BAD_ROW = ["Chess", "Practice", "Timer", "", "Every day", "", ""]


def write(path: Path, tabs: dict[str, Any]) -> None:
    path.write_text(json.dumps(tabs), encoding="utf-8")


def load(path: Path = FULL_FIXTURE) -> dict[str, list[list[Any]]]:
    return json.loads(path.read_text(encoding="utf-8"))


def test_a_bad_row_keeps_the_last_good_version_and_emails_once(tmp_path: Path,
                                                               make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    write(fixture, load())
    h = make_harness(sheet_fixture=str(fixture))
    good = h.sync()["cfg"]
    assert h.net.emails == []

    bad = load()
    bad["Activities"].append(BAD_ROW)
    bad["Rewards"][1][1] = 99  # a change that must not reach the watch with the bad row present
    write(fixture, bad)
    h.clock.advance(61)
    answer = h.sync(cfg=good["rev"])
    assert "cfg" not in answer  # still the last good version
    assert len(h.net.emails) == 1
    email = h.net.emails[0]
    assert email["to"] == ["lead@example.com"]
    assert email["from"] == "Family watch <onboarding@resend.dev>"
    assert "1 problem in the Sheet" in email["subject"]
    assert "row 13" in email["html"] and "Chess" in email["html"]
    assert "A Timer needs Minutes above 0" in email["html"]
    assert "keeps the last good version" in email["html"]

    for _ in range(5):  # an unfixed Sheet does not email at every sync
        h.clock.advance(61)
        assert "cfg" not in h.sync(cfg=good["rev"])
    assert len(h.net.emails) == 1

    h.restart()  # the last good version and the "already emailed" mark survive a restart
    h.clock.advance(61)
    assert h.sync()["cfg"] == good
    assert len(h.net.emails) == 1
    state = h.client.get("/admin/state", headers=ADMIN).json()
    assert state["cfg_source"] == "last good"
    assert state["sheet_problems"][0]["row"] == 13

    bad["Activities"][-1] = ["Chess", "Sometimes", "Tick", "", "", "", ""]  # a different problem
    write(fixture, bad)
    h.clock.advance(61)
    h.sync(cfg=good["rev"])
    assert len(h.net.emails) == 2 and "Group" in h.net.emails[1]["html"]

    bad["Activities"].pop()
    write(fixture, bad)
    h.clock.advance(61)
    fixed = h.sync(cfg=good["rev"])
    assert fixed["cfg"]["rew"][0]["p"] == 99
    assert len(h.net.emails) == 3
    assert "fine again" in h.net.emails[2]["subject"]
    h.clock.advance(61)
    h.sync(cfg=fixed["cfg"]["rev"])
    assert len(h.net.emails) == 3


def test_ignored_rows_are_emailed_but_the_version_is_accepted(tmp_path: Path,
                                                              make_harness: Callable[..., Harness]) -> None:
    tabs = load()
    tabs["Activities"][8][6] = 2  # a fourth weekly target (the laundry); the table's is then the extra one
    fixture = tmp_path / "sheet.json"
    write(fixture, tabs)
    h = make_harness(sheet_fixture=str(fixture))
    cfg = h.sync()["cfg"]
    assert sum(1 for a in cfg["act"] if a["wk"]) == 3
    assert len(h.net.emails) == 1
    assert "Set the table" in h.net.emails[0]["html"] and "weekly target" in h.net.emails[0]["html"]
    assert "The Sheet was accepted" in h.net.emails[0]["html"]


def test_built_in_rows_are_served_when_there_was_never_a_good_version(tmp_path: Path,
                                                                    make_harness: Callable[..., Harness]) -> None:
    tabs = load()
    tabs["Activities"].append(BAD_ROW)
    fixture = tmp_path / "sheet.json"
    write(fixture, tabs)
    h = make_harness(sheet_fixture=str(fixture))
    cfg = h.sync()["cfg"]
    assert [a["n"] for a in cfg["act"]] == [row[0] for row in load(STARTING_FIXTURE)["Activities"][1:]]
    assert h.client.get("/admin/state", headers=ADMIN).json()["cfg_source"] == "defaults"
    assert len(h.net.emails) == 1


def test_no_sheet_configured_serves_the_built_in_rows(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(sheet_fixture="")
    cfg = h.sync()["cfg"]
    assert len(cfg["act"]) == 10 and cfg["set"]["dl"] == -1
    assert h.net.requests == []


def test_the_sheet_is_read_at_most_once_a_minute(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    write(fixture, load())
    h = make_harness(sheet_fixture=str(fixture))
    first = h.sync()["cfg"]
    changed = load()
    changed["Rewards"][1][1] = 7
    write(fixture, changed)
    h.clock.advance(30)
    assert "cfg" not in h.sync(cfg=first["rev"])  # inside the 60 s cache
    h.clock.advance(31)
    assert h.sync(cfg=first["rev"])["cfg"]["rew"][0]["p"] == 7


def test_google_is_read_with_one_batch_get_and_a_service_account(make_harness: Callable[..., Harness]) -> None:
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import rsa

    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    pem = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                            serialization.NoEncryption()).decode()
    account = {"type": "service_account", "project_id": "p", "private_key_id": "k", "private_key": pem,
               "client_email": "watch@p.iam.gserviceaccount.com", "client_id": "1",
               "token_uri": "https://oauth2.googleapis.com/token"}
    h = make_harness(sheet_fixture="", sheet_id="SHEET123", google_sa_json=json.dumps(account))
    h.net.sheet = load()
    cfg = h.sync()["cfg"]
    assert cfg["set"]["dl"] == 1110 and len(cfg["tt"]) == 4

    calls = h.net.to_host("sheets.googleapis.com")
    assert len(calls) == 1  # five tabs, one call
    call = calls[0]
    assert call.url.path == "/v4/spreadsheets/SHEET123/values:batchGet"
    assert call.url.params.get_list("ranges") == ["Activities!A1:G", "Rewards!A1:D", "Timetable!A1:C",
                                                  "Countdowns!A1:B", "Settings!A1:B", "Bonus!A1:C", "Eggs!A1:A"]
    assert call.url.params["valueRenderOption"] == "FORMATTED_VALUE"
    assert call.headers["authorization"] == "Bearer google-token"
    assert len(h.net.to_host("oauth2.googleapis.com")) == 1

    h.clock.advance(61)
    h.sync(cfg=cfg["rev"])
    assert len(h.net.to_host("sheets.googleapis.com")) == 2
    assert len(h.net.to_host("oauth2.googleapis.com")) == 1  # the token is reused

    h.net.sheet_status = 403  # the Sheet was unshared: keep serving, and say so by email
    h.clock.advance(61)
    assert "cfg" not in h.sync(cfg=cfg["rev"])
    assert len(h.net.emails) == 1 and "Share the Sheet" in h.net.emails[0]["html"]
    h.net.sheet_status = 503  # a passing outage is not worth an email
    h.clock.advance(61)
    assert "cfg" not in h.sync(cfg=cfg["rev"])
    assert len(h.net.emails) == 1
    h.net.sheet_status = 200
    h.clock.advance(61)
    h.sync(cfg=cfg["rev"])
    assert "fine again" in h.net.emails[-1]["subject"] and len(h.net.emails) == 2


def test_a_link_shared_sheet_is_read_as_csv_without_credentials(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(sheet_fixture="", sheet_id="SHEET123", google_sa_json="")
    h.net.sheet = load()
    cfg = h.sync()["cfg"]
    assert cfg["set"]["dl"] == 1110 and len(cfg["tt"]) == 4

    calls = h.net.to_host("docs.google.com")
    assert [c.url.path for c in calls] == ["/spreadsheets/d/SHEET123/export"] * 7
    assert sorted(c.url.params["gid"] for c in calls) == ["0", "1", "2", "3", "4", "5", "6"]
    assert all(c.url.params["format"] == "csv" and "authorization" not in c.headers for c in calls)
    assert not h.net.to_host("sheets.googleapis.com") and not h.net.to_host("oauth2.googleapis.com")


def test_a_private_sheet_read_by_link_keeps_the_built_in_rows_and_says_why(
        make_harness: Callable[..., Harness]) -> None:
    h = make_harness(sheet_fixture="", sheet_id="SHEET123", google_sa_json="")
    h.net.sheet_status = 401
    cfg = h.sync()["cfg"]
    assert len(cfg["act"]) == 10  # the built-in starting rows
    state = h.client.get("/admin/state", headers=ADMIN).json()
    assert "Anyone with the link" in json.dumps(state)


def test_admin_sheet_check_forces_a_read_and_emails_new_problems(tmp_path: Path,
                                                                 make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    write(fixture, load())
    h = make_harness(sheet_fixture=str(fixture))
    h.sync()
    tabs = load()
    tabs["Activities"].append(BAD_ROW)
    write(fixture, tabs)
    h.clock.advance(5)  # inside the cache: only a forced read sees the change
    answer = h.client.post("/admin/sheet/check", headers=ADMIN).json()
    assert answer["ok"] == 0
    assert answer["problems"] == [{"tab": "Activities", "row": 13, "cells": ["Chess", "Practice", "Timer", "",
                                   "Every day", "", ""], "reason": "A Timer needs Minutes above 0", "fatal": True}]
    assert len(h.net.emails) == 1
    h.client.post("/admin/sheet/check", headers=ADMIN)
    assert len(h.net.emails) == 1


def test_emails_are_queued_when_resend_is_not_configured(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    tabs = load()
    tabs["Activities"].append(BAD_ROW)
    fixture = tmp_path / "sheet.json"
    write(fixture, tabs)
    h = make_harness(sheet_fixture=str(fixture), resend_api_key="")
    h.sync()
    assert h.net.emails == []
    state = h.client.get("/admin/state", headers=ADMIN).json()
    assert state["email_pending"] == 1 and state["on"]["email"] is False
