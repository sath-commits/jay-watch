"""The Bonus tab: peanuts the parents give by hand, each given exactly once."""

from __future__ import annotations

import json
from datetime import date
from pathlib import Path
from typing import Any, Callable

from app.sheet import read_bonus

from .conftest import FULL_FIXTURE, Harness

HEAD = ["Date", "Peanuts", "What for"]
TODAY = date(2026, 12, 25)


def rows_of(*rows: list[Any]) -> Any:
    return read_bonus({"Bonus": [HEAD, *rows]}, TODAY)


def test_rows_are_read_and_bad_ones_left_out() -> None:
    good, problems = rows_of(["12/25/2026", "3", "Helped her sister"], ["12/24", 2, "Shared"],
                             ["12/26/2026", 5, "Tomorrow"], ["12/1/2026", 5, "Long ago"],
                             ["12/25/2026", "", "Half typed"], ["12/25/2026", 4, ""])
    assert good == [(TODAY, 3, "Helped her sister"), (date(2026, 12, 24), 2, "Shared")] and not problems
    good, problems = rows_of(["someday", 3, "x"], [TODAY.isoformat(), -3, "x"], [TODAY.isoformat(), 500, "x"],
                             [TODAY.isoformat(), 1, "y" * 60])
    assert len(good) == 1 and len(good[0][2]) == 40
    assert [p.row for p in problems] == [2, 3, 4] and not any(p.fatal for p in problems)
    assert read_bonus({}, TODAY) == ([], [])
    assert read_bonus({"Bonus": [["Name"]]}, TODAY)[1][0].fatal is False
    # "1/1" typed on New Year's Eve, "12/31" read on New Year's Day
    assert read_bonus({"Bonus": [HEAD, ["12/31", 1, "a"]]}, date(2027, 1, 1))[0][0][0] == date(2026, 12, 31)


def test_each_bonus_is_given_once(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    tabs = json.loads(FULL_FIXTURE.read_text(encoding="utf-8"))
    h = make_harness(sheet_fixture=str(fixture))
    day = h.ctx.sheet._today("America/Los_Angeles", h.clock.now).isoformat()

    def sync(rows: list[list[Any]], held: int) -> Any:
        fixture.write_text(json.dumps({**tabs, "Bonus": [HEAD, *rows]}), encoding="utf-8")
        h.clock.advance(61)
        return h.sync(bon=held).get("bon")

    fixture.write_text(json.dumps(tabs), encoding="utf-8")
    assert "bon" not in h.sync(bon=0)  # no tab at all
    assert sync([[day, 3, "Helped"]], 0) == [[1, 3, "Helped"]]
    assert sync([[day, 3, "Helped"]], 0) == [[1, 3, "Helped"]]  # the answer was lost: sent again
    assert sync([[day, 3, "Helped"]], 1) is None
    assert sync([[day, 3, "Helped a friend"]], 1) is None  # a typo fixed
    assert sync([[day, 3, "Helped"], [day, 2, "Shared"]], 1) == [[2, 2, "Shared"]]
    assert sync([[day, 2, "Shared"], [day, 3, "Helped"]], 2) is None  # sorted
    assert sync([[day, 2, "Shared"], [day, 5, "Helped"]], 2) == [[3, 2, "Helped"]]  # raised by 2
    assert sync([[day, 2, "Shared"]], 3) is None  # nothing is taken back
    h.restart()
    assert sync([[day, 2, "Shared"], [day, 5, "Helped"]], 3) is None
    assert "bon" not in h.sync()  # an older build does not ask

    # The database was replaced: what the watch already has is not given again.
    h.ctx.db.execute("DELETE FROM bonus")
    h.ctx.db.execute("DELETE FROM sqlite_sequence WHERE name='bonus'")
    assert sync([[day, 7, "Helped"]], 3) is None
    assert sync([[day, 7, "Helped"], [day, 1, "New"]], 3) == [[4, 1, "New"]]


def test_a_free_treat_is_given_once_a_day(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    tabs = json.loads(FULL_FIXTURE.read_text(encoding="utf-8"))
    h = make_harness(sheet_fixture=str(fixture))
    day = h.ctx.sheet._today("America/Los_Angeles", h.clock.now).isoformat()

    def sync(rows: list[list[Any]], held: int) -> Any:
        fixture.write_text(json.dumps({**tabs, "Bonus": [HEAD, *rows]}), encoding="utf-8")
        h.clock.advance(61)
        return h.sync(bon=held).get("bon")

    more = [day, 0, "30 more minutes"]
    assert sync([more], 0) == [[1, 0, "30 more minutes"]]
    assert sync([more], 1) is None
    assert sync([more, [day, 2, "Helped"]], 1) == [[2, 2, "Helped"]]  # peanuts are counted as before
    assert sync([more, [day, 2, "Helped"], [day, 0, "Late bedtime"]], 2) == [[3, 0, "Late bedtime"]]


def test_a_free_row_for_the_games_carries_its_minutes(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    tabs = json.loads(FULL_FIXTURE.read_text(encoding="utf-8"))
    h = make_harness(sheet_fixture=str(fixture))
    day = h.ctx.sheet._today("America/Los_Angeles", h.clock.now).isoformat()
    rows = [[day, 0, "30 more minutes of games"], [day, 0, "30 more minutes with friends"],
            [day, 0, "900 minutes of games"], [day, 3, "10 minutes of games with a friend"]]
    fixture.write_text(json.dumps({**tabs, "Bonus": [HEAD, *rows]}), encoding="utf-8")
    assert h.sync(bon=0)["bon"] == [
        [1, 0, "30 more minutes of games", 30], [2, 0, "30 more minutes with friends"],
        [3, 0, "900 minutes of games", 240], [4, 3, "10 minutes of games with a friend"]]


def test_a_bad_bonus_row_never_stops_the_sheet(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    tabs = json.loads(FULL_FIXTURE.read_text(encoding="utf-8"))
    tabs["Bonus"] = [HEAD, ["never", 3, "x"]]
    fixture.write_text(json.dumps(tabs), encoding="utf-8")
    h = make_harness(sheet_fixture=str(fixture))
    assert h.sync(bon=0)["cfg"]["act"][0]["n"] == tabs["Activities"][1][0]
    assert "Left out" in h.net.emails[0]["html"]
