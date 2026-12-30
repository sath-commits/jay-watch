"""The Eggs tab: real treats inside the weekly egg."""

from __future__ import annotations

import json
from datetime import date
from pathlib import Path
from typing import Callable

from app.sheet import build_config, default_tabs

from .conftest import PARENT2_PHONE, PARENT1_PHONE, NOW, Harness
from .test_whatsapp import open_windows

TODAY = date(2026, 12, 25)


def test_treats_reach_the_watch_and_a_bad_row_never_stops_the_sheet() -> None:
    plain = build_config(default_tabs(), TODAY).cfg
    assert plain is not None and "egg" not in plain
    rows = [["Treat"], ["Chocolate"], [""], ["10 more minutes of games"], ["chocolate"], ["x" * 29]]
    built = build_config({**default_tabs(), "Eggs": rows}, TODAY)
    assert built.cfg is not None
    assert [(t["n"], t["fx"]) for t in built.cfg["egg"]] == [("Chocolate", 0), ("10 more minutes of games", 10)]
    assert [(p.row, p.fatal) for p in built.problems] == [(5, False), (6, False)]
    assert build_config({**default_tabs(), "Eggs": [["Nope"], ["a"]]}, TODAY).cfg == plain


def test_the_parents_hear_what_she_won(tmp_path: Path, make_harness: Callable[..., Harness]) -> None:
    fixture = tmp_path / "sheet.json"
    fixture.write_text(json.dumps({**default_tabs(), "Eggs": [["Treat"], ["Chocolate"]]}), encoding="utf-8")
    h = make_harness(sheet_fixture=str(fixture))
    open_windows(h)
    treat = h.sync()["cfg"]["egg"][0]["id"]
    h.sync(seq=0, ev=[[NOW, "egg", 202652, 0], [NOW, "egg", 202652, 0, treat]])
    for phone in (PARENT1_PHONE, PARENT2_PHONE):  # once: the first egg held no treat
        assert h.net.wa_texts(phone) == ['Your child finished the week and Jay\'s egg hatched. The treat inside: "Chocolate".']
