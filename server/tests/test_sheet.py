"""The pure Sheet -> config function: shape, ids, validation."""

from __future__ import annotations

import copy
import json
from datetime import date
from pathlib import Path
from typing import Any

import pytest

from app import sheet
from app.sheet import build, build_config, config_rev, snake_minutes, stable_id

from .conftest import FULL_FIXTURE, STARTING_FIXTURE

TODAY = date(2026, 12, 16)


def tabs(path: Path = STARTING_FIXTURE) -> dict[str, list[list[Any]]]:
    return json.loads(path.read_text(encoding="utf-8"))


def reasons(problems: list[sheet.Problem]) -> str:
    return " / ".join(p.reason for p in problems)


def test_starting_rows_give_the_protocol_shape() -> None:
    cfg, problems = build(tabs(), TODAY)
    assert problems == []
    assert cfg is not None
    assert list(cfg) == ["rev", "act", "rew", "tt", "cd", "set"]
    assert [a["n"] for a in cfg["act"]] == [
        "Homework", "Read a few pages", "Put toys away", "Put shoes away",
        "Piano", "Drawing", "Math", "Clothes in the washer", "Set the table", "Reading"]
    for a in cfg["act"]:
        assert list(a) == ["id", "n", "g", "k", "m", "d", "at", "wk"]
        assert all(isinstance(a[k], int) for k in ("id", "g", "k", "m", "d", "at", "wk"))
        assert 1 <= a["id"] <= 65535
    by_name = {a["n"]: a for a in cfg["act"]}
    assert by_name["Homework"] == {"id": by_name["Homework"]["id"], "n": "Homework", "g": 0, "k": 0, "m": 0,
                                   "d": 127, "at": -1, "wk": 0}
    assert (by_name["Piano"]["g"], by_name["Piano"]["k"], by_name["Piano"]["m"]) == (1, 1, 20)
    assert (by_name["Drawing"]["m"], by_name["Math"]["m"]) == (15, 15)
    assert (by_name["Clothes in the washer"]["g"], by_name["Clothes in the washer"]["k"]) == (1, 0)
    assert (by_name["Reading"]["g"], by_name["Reading"]["k"]) == (2, 1)
    assert [(r["n"], r["p"], r["we"], r["mx"], r["fx"]) for r in cfg["rew"]] == [
        ("20 min YouTube", 20, 0, 0, 0), ("Stay up 15 min later", 15, 1, 0, 0), ("Friday movie pick", 40, 0, 0, 0),
        ("Ice cream trip", 60, 0, 0, 0), ("10 more minutes of games", 10, 0, 0, 10),
        ("A small toy", 50, 0, 0, 0), ("Trip to the playground", 30, 0, 0, 0),
        ("Family game night", 30, 1, 0, 0), ("Playdate with a friend", 50, 1, 0, 0),
        ("Bake cookies together", 40, 0, 0, 0)]
    for r in cfg["rew"]:
        assert list(r) == ["id", "n", "p", "we", "mx", "fx"]
    assert cfg["tt"] == [] and cfg["cd"] == []
    assert cfg["set"] == {"qs": [-1, -1], "qsd": 31, "qb": [-1, -1], "wake": -1, "bed": -1, "dl": -1,
                          "rest": 1, "bri": 1, "scr": 5, "snk": 10, "mth": 0}
    assert list(cfg["set"]) == ["qs", "qsd", "qb", "wake", "bed", "dl", "rest", "bri", "scr", "snk", "mth"]


def test_full_fixture_times_days_timetable_countdowns_settings() -> None:
    built = build_config(tabs(FULL_FIXTURE), TODAY)
    assert built.problems == []
    cfg = built.cfg
    assert cfg is not None
    by_name = {a["n"]: a for a in cfg["act"]}
    assert by_name["Homework"]["d"] == 31
    assert by_name["Read a few pages"]["d"] == 0b0010101
    assert by_name["Put shoes away"]["d"] == 127  # blank means every day
    assert (by_name["Piano"]["at"], by_name["Piano"]["wk"], by_name["Piano"]["m"]) == (1020, 5, 20)
    assert (by_name["Drawing"]["at"], by_name["Drawing"]["d"], by_name["Drawing"]["wk"]) == (1050, 31, 3)
    assert (by_name["Math"]["at"], by_name["Math"]["d"], by_name["Math"]["m"]) == (600, 96, 15)
    assert by_name["Reading"]["at"] == 1155
    assert len(cfg["act"]) == 10  # the fully blank row is skipped
    assert cfg["tt"] == [[1, 535, "Morning meeting"], [1, 570, "Math"], [2, 780, "Library"], [5, 840, "Art"]]
    assert cfg["cd"] == [["Your birthday", 20270501], ["School play", 20270114]]  # the past date is left out
    assert cfg["set"] == {"qs": [510, 930], "qsd": 31, "qb": [1200, 390], "wake": 390, "bed": 1200,
                          "dl": 1110, "rest": 1, "bri": 0, "scr": 5, "snk": 10, "mth": 0}
    assert built.tz_name == "America/Los_Angeles"
    assert [r["mx"] for r in cfg["rew"]] == [3, 0, 1, 0, 0]


def test_rev_is_sha256_of_the_canonical_config_and_changes_with_content() -> None:
    cfg, _ = build(tabs(), TODAY)
    assert cfg is not None
    assert cfg["rev"] == config_rev(cfg) and len(cfg["rev"]) == 8
    int(cfg["rev"], 16)
    again, _ = build(tabs(), TODAY)
    assert again == cfg
    changed = tabs()
    changed["Rewards"][1][1] = 6
    other, _ = build(changed, TODAY)
    assert other is not None and other["rev"] != cfg["rev"]


def test_ids_are_stable_16_bit_never_zero_and_probe_on_collision() -> None:
    taken: set[int] = set()
    first = stable_id("Piano", taken)
    assert first == stable_id("  piano ", set()) and 1 <= first <= 65535
    assert stable_id("Piano", taken) == first % 65535 + 1  # the same hash again: +1
    assert stable_id("x", {n for n in range(1, 65535)}) == 65535
    cfg, _ = build(tabs(), TODAY)
    assert cfg is not None
    assert len({a["id"] for a in cfg["act"]}) == len(cfg["act"])
    moved = tabs()
    moved["Activities"].insert(1, ["Chess", "Practice", "Tick", "", "", "", ""])
    cfg2, _ = build(moved, TODAY)
    assert cfg2 is not None
    assert {a["n"]: a["id"] for a in cfg["act"]}.items() <= {a["n"]: a["id"] for a in cfg2["act"]}.items()


def test_snake_ticket_minutes() -> None:
    assert snake_minutes("10 more minutes of Snake") == 10
    assert snake_minutes("10 more minutes of games") == 10
    assert snake_minutes("10 extra minutes of game") == 10
    assert snake_minutes("20 min board game") == 0
    assert snake_minutes("Board game night, 30 min") == 0
    assert snake_minutes("Snake: 5 min extra") == 5
    assert snake_minutes("Snake time") == 0
    assert snake_minutes("20 min YouTube") == 0


@pytest.mark.parametrize("row,reason", [
    (["Chess", "Sometimes", "Tick", "", "", "", ""], "Group"),
    (["Chess", "Practice", "Stopwatch", "", "", "", ""], "Kind"),
    (["Chess", "Practice", "Timer", "", "", "", ""], "A Timer needs Minutes above 0"),
    (["Chess", "Practice", "Timer", 0, "", "", ""], "A Timer needs Minutes above 0"),
    (["Chess", "Practice", "Timer", "ten", "", "", ""], "not a whole number"),
    (["Chess", "Practice", "Timer", -5, "", "", ""], "negative"),
    (["Chess", "Practice", "Timer", 2.5, "", "", ""], "not a whole number"),
    (["", "Practice", "Tick", "", "", "", ""], "Name is empty"),
    (["A name that is far too long to fit", "Practice", "Tick", "", "", "", ""], "characters long"),
    (["homework", "Practice", "Tick", "", "", "", ""], "used twice"),
    (["Chess", "Practice", "Tick", "", "Funday", "", ""], "is not a day"),
    (["Chess", "Practice", "Tick", "", "", "25:00", ""], "is not a time"),
    (["Chess", "Practice", "Tick", "", "", "", "lots"], "Weekly target"),
    (["Chess", "Practice", "Tick", "", "", "", 9], "between 0 and 7"),
])
def test_a_bad_activity_row_rejects_the_version(row: list[Any], reason: str) -> None:
    data = tabs()
    data["Activities"].append(row)
    cfg, problems = build(data, TODAY)
    assert cfg is None
    assert len(problems) == 1
    problem = problems[0]
    assert (problem.tab, problem.row, problem.fatal) == ("Activities", 12, True)
    assert reason in problem.reason
    assert problem.cells == [sheet.cell_str(c) for c in row]


@pytest.mark.parametrize("tab,row,reason", [
    ("Rewards", ["Zoo trip", "", "Any", ""], "Peanuts is empty"),
    ("Rewards", ["Zoo trip", 5, "Tuesdays", ""], "Allowed days"),
    ("Rewards", ["Zoo trip", -1, "Any", ""], "negative"),
    ("Rewards", ["Ice cream trip", 5, "Any", ""], "listed twice"),
    ("Timetable", ["Someday", "9:00", "Math"], "is not a day"),
    ("Timetable", ["Monday", "", "Math"], "Start is empty"),
    ("Timetable", ["Monday", "9 o'clock", "Math"], "is not a time"),
    ("Countdowns", ["Trip", "the 5th"], "is not a date"),
    ("Countdowns", ["", "2027-01-01"], "Name is empty"),
    ("Settings", ["Bed time alarm", "8pm"], "is not a setting"),
    ("Settings", ["Math level", "Level 9"], "Math level"),
    ("Settings", ["Rest days per week", 9], "between 0 and 7"),
    ("Settings", ["Screen timeout seconds", "0"], "between 3 and 60"),
    ("Settings", ["Default brightness", "Blinding"], "Default brightness"),
    ("Settings", ["Time zone", "Mars/Olympus"], "not a known zone"),
    ("Settings", ["Wake-up alarm", "early"], "is not a time"),
    ("Settings", ["School quiet start", "8:30 AM"], "need both a start and an end"),
])
def test_bad_rows_in_the_other_tabs(tab: str, row: list[Any], reason: str) -> None:
    data = tabs()
    if tab == "Settings":  # replace the setting's own row, do not list it twice
        data[tab] = [r for r in data[tab] if r[0] != row[0]]
    data[tab].append(row)
    cfg, problems = build(data, TODAY)
    assert cfg is None
    assert reason in reasons(problems)
    assert all(p.tab == tab and p.fatal for p in problems)


def test_a_setting_listed_twice_and_missing_columns_and_tabs_are_fatal() -> None:
    data = tabs()
    data["Settings"].append(["Math level", "Level 2"])
    assert "listed twice" in reasons(build(data, TODAY)[1])
    data = tabs()
    data["Rewards"][0] = ["Ticket", "Cost", "Allowed days", "Max per week"]
    cfg, problems = build(data, TODAY)
    assert cfg is None and 'The column "Peanuts" is missing' in reasons(problems)
    data = tabs()
    del data["Timetable"]
    cfg, problems = build(data, TODAY)
    assert cfg is None and 'The tab "Timetable" is missing' in reasons(problems)


def test_the_fourth_weekly_target_is_ignored_and_reported_not_fatal() -> None:
    data = tabs(FULL_FIXTURE)  # Piano 5, Drawing 3, the table 1 already carry targets
    data["Activities"][8][6] = 4  # the laundry, before the table in Sheet order
    cfg, problems = build(data, TODAY)
    assert cfg is not None
    assert {a["n"]: a["wk"] for a in cfg["act"] if a["wk"]} == {"Piano": 5, "Drawing": 3, "Clothes in the washer": 4}
    assert "Set the table" in [a["n"] for a in cfg["act"]]  # the activity itself stays
    assert len(problems) == 1
    problem = problems[0]
    assert (problem.tab, problem.row, problem.fatal) == ("Activities", 10, False)
    assert problem.cells[0] == "Set the table" and "weekly target" in problem.reason


def test_rows_over_the_protocol_limits_are_left_out_and_reported() -> None:
    data = tabs()
    data["Activities"] += [[f"Extra {i}", "Practice", "Tick", "", "", "", ""] for i in range(20)]
    data["Rewards"] += [[f"Prize {i}", 1, "Any", ""] for i in range(9)]
    data["Timetable"] += [["Monday", f"{8 + i // 6}:{(i % 6) * 10:02d}", f"Slot {i}"] for i in range(62)]
    data["Countdowns"] += [[f"Day {i}", f"2027-01-{i + 1:02d}"] for i in range(10)]
    cfg, problems = build(data, TODAY)
    assert cfg is not None
    assert (len(cfg["act"]), len(cfg["rew"]), len(cfg["tt"]), len(cfg["cd"])) == (24, 12, 60, 8)
    assert not any(p.fatal for p in problems)
    counts = {tab: sum(1 for p in problems if p.tab == tab) for tab in sheet.TAB_NAMES}
    assert counts == {"Activities": 6, "Rewards": 7, "Timetable": 2, "Countdowns": 2, "Settings": 0}
    assert cfg["act"][-1]["n"] == "Extra 13" and problems[0].cells[0] == "Extra 14"


def test_numbers_may_come_as_strings_or_numbers() -> None:
    data = copy.deepcopy(tabs())
    as_text = copy.deepcopy(data)
    for tab in as_text.values():
        for row in tab:
            row[:] = [str(c) if isinstance(c, (int, float)) else c for c in row]
    assert build(as_text, TODAY) == build(data, TODAY)


def test_settings_variants() -> None:
    data = tabs()
    values = {"Math level": "Level 3", "Default brightness": "High", "School days": "Mon-Thu",
              "School quiet start": "8:30", "School quiet end": "15:30", "Snake minutes per day": "0",
              "Time zone": "Asia/Kolkata"}
    for row in data["Settings"][1:]:
        row[1] = values.get(row[0], row[1])
    built = build_config(data, TODAY)
    assert built.cfg is not None
    assert built.cfg["set"]["mth"] == 3 and built.cfg["set"]["bri"] == 2 and built.cfg["set"]["snk"] == 0
    assert built.cfg["set"]["qs"] == [510, 930] and built.cfg["set"]["qsd"] == 15
    assert built.tz_name == "Asia/Kolkata" and sheet.read_time_zone(data) == "Asia/Kolkata"
    assert "mus" not in built.cfg["set"]  # Main, or no row, is what a watch does by itself
    for value, side, ok in (("Side", True, True), ("side chat", True, True), ("Main", False, True),
                            ("", False, True), ("Other", False, False)):
        for row in data["Settings"]:
            if row[0] == "Muse chat":
                row[1] = value
        chat = build_config(data, TODAY)
        assert (chat.cfg is not None) == ok
        if chat.cfg:
            assert chat.cfg["set"].get("mus") == (1 if side else None)
    assert "tz" not in built.cfg["set"]  # the time zone is the server's business: `off` and `dst` carry it


def test_cli_checks_a_fixture_offline(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    assert sheet.main(["--check", str(STARTING_FIXTURE), "--date", "2026-12-16"]) == 0
    printed = capsys.readouterr().out
    assert json.loads(printed)["act"][0]["n"] == "Homework"
    data = tabs()
    data["Activities"].append(["Chess", "Practice", "Timer", "", "", "", ""])
    bad = tmp_path / "bad.json"
    bad.write_text(json.dumps(data), encoding="utf-8")
    assert sheet.main(["--check", str(bad)]) == 1
    printed = capsys.readouterr().out
    assert "REJECTED: Activities row 12" in printed and "A Timer needs Minutes above 0" in printed
