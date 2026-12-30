"""The weekly summary and its "anything odd" list."""

from __future__ import annotations

from typing import Any

from app import scheduler

from .conftest import ADMIN, Harness, at


def fill_week(h: Harness) -> dict[str, int]:
    """Monday 14 to Wednesday 16 December 2026 as the watch would log them."""
    ids = h.ids()
    hw, tamil, dishes, clothes = (ids[n] for n in ("Homework", "Read a few pages", "Put toys away",
                                                   "Put shoes away"))
    piano, reading, youtube = ids["Piano"], ids["Reading"], ids["20 min YouTube"]
    mon, tue, wed = (lambda *hm, d=d: at(2026, 12, d, *hm) for d in (14, 15, 16))
    events: list[list[Any]] = [
        # Monday: every must-do ticked within one minute; a normal day otherwise.
        [mon(6, 45), "slp", at(2026, 12, 13, 20, 30), mon(6, 30)],
        [mon(9, 0), "stp", 1200, 14], [mon(12, 0), "stp", 1800, 20],
        [mon(13, 0), "bat", 3900, 60, 0], [mon(16, 0), "bat", 3800, 41, 0],
        [mon(17, 2, 5), "done", hw, 0, 0], [mon(17, 2, 15), "done", tamil, 0, 0],
        [mon(17, 2, 30), "done", dishes, 0, 0], [mon(17, 2, 50), "done", clothes, 0, 0],
        [mon(17, 40), "done", piano, 20, 1], [mon(19, 0), "read", reading, 20],
        # Tuesday: a tick in school hours, and no steps at all.
        [tue(6, 40), "slp", mon(20, 45), tue(6, 35)],
        [tue(10, 15), "done", hw, 0, 0], [tue(16, 0), "done", dishes, 0, 0], [tue(16, 30), "done", clothes, 0, 0],
        [tue(17, 5), "done", piano, 20, 1], [tue(18, 0), "bat", 3700, 35, 0], [tue(19, 10), "read", reading, 25],
        # Wednesday: undos, a tick after bedtime, a ticket, a low battery, failed syncs, a rollback.
        [wed(8, 0), "stp", 900, 8],
        [wed(16, 0), "done", dishes, 0, 0], [wed(16, 1), "undo", dishes], [wed(16, 5), "done", dishes, 0, 0],
        [wed(16, 6), "undo", dishes], [wed(16, 10), "done", clothes, 0, 0], [wed(16, 11), "undo", clothes],
        [wed(17, 0), "tkt", youtube, 5],
        [wed(19, 0), "bat", 3500, 12, 0], [wed(19, 10), "bat", 3450, 9, 0], [wed(20, 0), "bat", 3800, 30, 1],
        [wed(19, 30), "sys", 4, 3], [wed(19, 31), "sys", 3, 0],
        [wed(21, 15), "done", hw, 0, 0],
    ]
    h.clock.now = at(2026, 12, 16, 21, 30)
    assert h.sync(seq=0, ev=events)["ack"] == len(events)
    return ids


def test_weekly_summary_facts_and_oddities(harness: Harness) -> None:
    fill_week(harness)
    harness.clock.now = at(2026, 12, 20, 18, 0)  # Sunday evening
    response = harness.client.post("/admin/summary?send=0", headers=ADMIN)
    assert response.status_code == 200
    body = response.json()
    s = body["summary"]
    assert s["week"] == "2026-12-14 to 2026-12-20" and body["sent"] is False
    assert harness.net.emails == []

    mon, tue, wed, thu = s["days"][:4]
    assert mon["done"] == ["Homework", "Piano", "Put shoes away", "Put toys away", "Read a few pages"]
    assert (mon["must_done"], mon["must_of"], mon["chore_day"]) == (4, 4, True)
    assert (mon["steps"], mon["active_min"], mon["reading_min"], mon["battery_low"]) == (3000, 34, 20, 41)
    assert (tue["must_done"], tue["must_of"], tue["chore_day"]) == (3, 3, True)  # no Read a few pages on Tuesday
    assert (tue["steps"], tue["reading_min"], tue["battery_low"]) == (0, 25, 35)
    assert wed["done"] == ["Homework"] and wed["undos"] == 3 and wed["battery_low"] == 9
    assert (wed["must_done"], wed["must_of"], wed["chore_day"]) == (1, 4, False)
    assert wed["must_open"] == ["Read a few pages", "Put toys away", "Put shoes away"]
    assert thu["events"] == 0 and thu["chore_day"] is False

    quest = s["quest"]
    assert quest["targets"] == [{"activity": "Piano", "target": 5, "done": 2, "met": False},
                                {"activity": "Drawing", "target": 3, "done": 0, "met": False},
                                {"activity": "Set the table", "target": 1, "done": 0, "met": False}]
    assert (quest["chore_days"], quest["chore_days_needed"], quest["rest_days_allowed"]) == (2, 6, 1)
    assert quest["met"] is False and quest["egg_hatched"] is False

    assert s["tickets"] == [{"when": "Wed 5:00 PM", "peanuts": 5, "ticket": "20 min YouTube"}]
    assert s["reading_min"] == 45
    assert s["sleep"] == [{"woke": "Mon", "from": "8:30 PM", "to": "6:30 AM", "hours": 10.0},
                          {"woke": "Tue", "from": "8:45 PM", "to": "6:35 AM", "hours": 9.8}]
    assert s["battery_under_15"] == [{"when": "Wed 7:00 PM", "pct": 9}]

    odd = "\n".join(s["odd"])
    assert ("Mon: every item ticked that day (4) was ticked within one minute, at 5:02 PM: Homework, "
            "Read a few pages, Put toys away, Put shoes away.") in odd
    assert "Tue: Homework ticked at 10:15 AM, during school quiet hours." in odd
    assert "Tue: 4 item(s) done but zero steps counted." in odd
    assert "Wed: 3 ticks were taken back." in odd
    assert "Wed: Homework ticked at 9:15 PM, after bedtime." in odd
    assert "Wed: an update was rolled back at 7:31 PM." in odd
    assert "Failed syncs: 3 in all, 3 in a row at worst." in odd
    assert "Thu: nothing arrived from the watch." in odd and "Sat: nothing arrived from the watch." in odd
    assert "Mon: Piano" not in odd  # a timer finished at 5:40 PM is not odd
    assert "Sun:" not in odd  # today is not over

    page = body["html"]
    assert page.startswith("<div") and "Anything odd" in page and "Weekly quest: Not done." in page
    assert "20 min YouTube" in page and "9%" in page and "2 of 5 days" in page
    for external in ("http://", "https://", "<img", "<link", "<script", "url("):
        assert external not in page


def test_a_clean_week_has_nothing_odd_and_a_met_quest(harness: Harness) -> None:
    ids = harness.ids()
    events: list[list[Any]] = []
    for day in range(14, 21):  # Monday to Sunday
        weekday = day - 14
        events.append([at(2026, 12, day, 7, 0), "stp", 500, 5])
        for hour, name in ((16, "Homework"), (17, "Put toys away"), (18, "Put shoes away")):
            if name != "Homework" or weekday < 5:
                events.append([at(2026, 12, day, hour, 5), "done", ids[name], 0, 0])
        if weekday in (0, 2, 4):
            events.append([at(2026, 12, day, 16, 20), "done", ids["Read a few pages"], 0, 0])
        if weekday < 5:
            events.append([at(2026, 12, day, 17, 30), "done", ids["Piano"], 20, 1])
        if weekday < 3:
            events.append([at(2026, 12, day, 17, 55), "done", ids["Drawing"], 15, 1])
        if weekday == 5:
            events.append([at(2026, 12, day, 11, 0), "done", ids["Set the table"], 0, 0])
            events.append([at(2026, 12, day, 12, 0), "egg", 202651, 3])
    harness.clock.now = at(2026, 12, 20, 19, 0)
    harness.sync(seq=0, ev=events)
    s = harness.client.post("/admin/summary", headers=ADMIN).json()["summary"]
    assert s["odd"] == []
    assert s["quest"]["met"] is True and s["quest"]["egg_hatched"] is True and s["quest"]["chore_days"] == 7
    assert all(t["met"] for t in s["quest"]["targets"])
    page = harness.client.post("/admin/summary", headers=ADMIN).json()["html"]
    assert "Nothing odd this week." in page and "Weekly quest: Done. The egg hatched." in page


def test_summary_for_another_week_and_send(harness: Harness) -> None:
    fill_week(harness)
    harness.clock.now = at(2026, 12, 23, 9, 0)  # the Wednesday after
    last = harness.client.post("/admin/summary?week=2026-12-16&send=1", headers=ADMIN).json()
    assert last["summary"]["week"] == "2026-12-14 to 2026-12-20" and last["summary"]["complete"] is True
    assert last["sent"] is True
    (email,) = harness.net.emails
    assert email["subject"] == "Your child's week: 2026-12-14 to 2026-12-20" and email["html"] == last["html"]
    assert harness.client.post("/admin/summary?week=soon", headers=ADMIN).status_code == 400
    this = harness.client.post("/admin/summary", headers=ADMIN).json()["summary"]
    assert this["week"] == "2026-12-21 to 2026-12-27" and this["complete"] is False
    assert [d["future"] for d in this["days"]] == [False, False, False, True, True, True, True]


def test_the_summary_is_emailed_once_on_sunday_at_six(harness: Harness) -> None:
    def weekly() -> list[dict[str, Any]]:
        # Her tickets of the week go by email too: nobody answers on WhatsApp here.
        return [e for e in harness.net.emails if e["subject"].startswith("Your child's week")]

    fill_week(harness)
    harness.clock.now = at(2026, 12, 19, 18, 30)  # Saturday
    scheduler.tick(harness.ctx)
    harness.clock.now = at(2026, 12, 20, 17, 59)  # Sunday, a minute early
    scheduler.tick(harness.ctx)
    assert weekly() == []
    harness.clock.now = at(2026, 12, 20, 18, 0)
    scheduler.tick(harness.ctx)
    assert [e["subject"] for e in weekly()] == ["Your child's week: 2026-12-14 to 2026-12-20"]
    assert "Anything odd" in weekly()[0]["html"]
    for minutes in (1, 2, 300):
        harness.clock.now = at(2026, 12, 20, 18, 0) + minutes * 60
        scheduler.tick(harness.ctx)
    harness.restart()
    harness.clock.now = at(2026, 12, 20, 23, 30)
    scheduler.tick(harness.ctx)
    assert len(weekly()) == 1  # once per week, also across a restart
    harness.clock.now = at(2026, 12, 27, 18, 5)
    scheduler.tick(harness.ctx)
    assert [e["subject"] for e in weekly()][1] == "Your child's week: 2026-12-21 to 2026-12-27"
