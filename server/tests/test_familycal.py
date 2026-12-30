"""The family calendar: an iCal feed turned into timetable rows for the week."""
from __future__ import annotations

from datetime import date
from zoneinfo import ZoneInfo

import httpx

from app.db import DB
from app.familycal import MAX_ROWS, CalendarService, clean_name, merge, rows_for_week

LA = ZoneInfo("America/Los_Angeles")
MONDAY = date(2026, 12, 21)

ICS = """BEGIN:VCALENDAR
VERSION:2.0
PRODID:-//test//EN
BEGIN:VEVENT
UID:piano
DTSTART;TZID=America/Los_Angeles:20261103T170000
DTEND;TZID=America/Los_Angeles:20261103T173000
RRULE:FREQ=WEEKLY;BYDAY=TU
SUMMARY:Piano class
END:VEVENT
BEGIN:VEVENT
UID:swim
DTSTART:20261224T000000Z
DTEND:20261224T010000Z
SUMMARY:Swimming \U0001F3CA with coach
END:VEVENT
BEGIN:VEVENT
UID:allday
DTSTART;VALUE=DATE:20261222
DTEND;VALUE=DATE:20261223
SUMMARY:Pyjama day
END:VEVENT
BEGIN:VEVENT
UID:gone
DTSTART;TZID=America/Los_Angeles:20261222T090000
DTEND;TZID=America/Los_Angeles:20261222T100000
STATUS:CANCELLED
SUMMARY:Cancelled thing
END:VEVENT
BEGIN:VEVENT
UID:later
DTSTART;TZID=America/Los_Angeles:20261228T090000
DTEND;TZID=America/Los_Angeles:20261228T100000
SUMMARY:Next Monday is outside the week
END:VEVENT
BEGIN:VEVENT
UID:art
DTSTART;TZID=America/New_York:20261221T183000
DTEND;TZID=America/New_York:20261221T193000
SUMMARY:Art club (a very long name that will not fit on the watch)
END:VEVENT
END:VCALENDAR
"""


def test_week_rows() -> None:
    rows = rows_for_week(ICS, MONDAY, LA)
    assert rows == [
        [1, 15 * 60 + 30, "Art club (a very long nam..."],  # 18:30 New York is 15:30 here, today
        [2, 17 * 60, "Piano class"],                        # the weekly repeat, on Tuesday
        [3, 16 * 60, "Swimming with coach"],                # midnight UTC on the 24th is Wednesday 16:00
    ]
    assert all(len(r[2]) <= 28 for r in rows)


def test_week_moves_with_today() -> None:
    # On Wednesday the window is Wed..Tue: Monday's one-off is gone, next Monday's is in.
    rows = rows_for_week(ICS, date(2026, 12, 23), LA)
    assert [r[2] for r in rows] == ["Swimming with coach", "Next Monday is outside th...", "Piano class"]


def test_too_many_keeps_the_soonest() -> None:
    events = "".join(
        f"BEGIN:VEVENT\nUID:e{i}\nDTSTART;TZID=America/Los_Angeles:202612{21 + i % 7:02d}T{8 + i // 7:02d}0000\n"
        f"SUMMARY:Event {i}\nEND:VEVENT\n" for i in range(56))
    rows = rows_for_week("BEGIN:VCALENDAR\nVERSION:2.0\nPRODID:x\n" + events + "END:VCALENDAR\n", MONDAY, LA)
    assert len(rows) == MAX_ROWS
    assert rows[0][0] == 1 and rows[-1][0] == 5  # eight a day: the weekend is what was dropped


def test_clean_name() -> None:
    assert clean_name("  Tamil   class \u0ba4\u0bae\u0bbf\u0bb4\u0bcd ") == "Tamil class"
    assert clean_name("\U0001F3B9") == ""


def test_merge_keeps_the_sheet_first() -> None:
    sheet = [[1, 535, "Morning meeting"], [2, 780, "Library"]]
    cal = [[1, 535, "Morning meeting"], [1, 930, "Piano class"], [3, 600, "Dentist"]]
    assert merge(sheet, cal, 60) == [[1, 535, "Morning meeting"], [1, 930, "Piano class"], [2, 780, "Library"],
                                     [3, 600, "Dentist"]]
    assert merge(sheet, cal, 3) == [[1, 535, "Morning meeting"], [1, 930, "Piano class"], [2, 780, "Library"]]


def _service(tmp_path, handler, clock):  # type: ignore[no-untyped-def]
    db = DB(tmp_path / "t.db")
    http = httpx.Client(transport=httpx.MockTransport(handler))
    return CalendarService(db, http, "https://calendar.example/secret-token/basic.ics", clock)


def test_service_caches_and_survives_a_bad_read(tmp_path, caplog) -> None:  # type: ignore[no-untyped-def]
    calls = {"n": 0, "fail": False}
    now = {"t": 1_000_000}

    def handler(request: httpx.Request) -> httpx.Response:
        calls["n"] += 1
        if calls["fail"]:
            return httpx.Response(500)
        return httpx.Response(200, text=ICS)

    svc = _service(tmp_path, handler, lambda: now["t"])
    assert len(svc.rows(MONDAY, LA)) == 3
    assert len(svc.rows(MONDAY, LA)) == 3
    assert calls["n"] == 1                      # inside 15 minutes: no second read
    assert len(svc.rows(MONDAY, LA, fetch=False)) == 3
    now["t"] += 16 * 60
    calls["fail"] = True
    assert len(svc.rows(MONDAY, LA)) == 3       # the last good copy is served
    st = svc.status()
    assert calls["n"] == 2 and st.on and st.error == "HTTP 500" and st.events == 3
    assert "secret-token" not in caplog.text    # the address never reaches a log


def test_service_refuses_what_is_not_a_calendar(tmp_path) -> None:  # type: ignore[no-untyped-def]
    svc = _service(tmp_path, lambda request: httpx.Response(200, text="<html>sign in</html>"), lambda: 5)
    assert svc.rows(MONDAY, LA) == []
    assert svc.status().error != ""


def test_off_without_an_address(tmp_path) -> None:  # type: ignore[no-untyped-def]
    db = DB(tmp_path / "t.db")
    svc = CalendarService(db, httpx.Client(), "http://not-https.example/x.ics", lambda: 5)
    assert not svc.enabled and svc.rows(MONDAY, LA) == []


def test_the_sheet_service_adds_the_week(tmp_path) -> None:  # type: ignore[no-untyped-def]
    from app.sheet import SheetService, default_tabs

    class Fixed:
        def fetch(self):  # type: ignore[no-untyped-def]
            return default_tabs()

    class Mail:
        def enqueue(self, subject: str, html: str) -> int:
            return 0

    class Week:
        def __init__(self) -> None:
            self.fetches: list[bool] = []

        def rows(self, today, tz, fetch=True):  # type: ignore[no-untyped-def]
            self.fetches.append(fetch)
            return [[2, 17 * 60, "Piano class"]]

    now = 1_797_800_000
    plain = SheetService(DB(tmp_path / "a.db"), Fixed(), Mail(), "America/Los_Angeles", lambda: now).current()
    week = Week()
    with_cal = SheetService(DB(tmp_path / "b.db"), Fixed(), Mail(), "America/Los_Angeles", lambda: now, week).current()
    assert [2, 17 * 60, "Piano class"] in with_cal.cfg["tt"]
    assert len(with_cal.cfg["tt"]) == len(plain.cfg["tt"]) + 1
    assert with_cal.cfg["rev"] != plain.cfg["rev"]  # so the watch fetches the new list
    assert week.fetches == [True]


def test_a_broken_calendar_changes_nothing(tmp_path) -> None:  # type: ignore[no-untyped-def]
    from app.sheet import SheetService, default_tabs

    class Fixed:
        def fetch(self):  # type: ignore[no-untyped-def]
            return default_tabs()

    class Mail:
        def enqueue(self, subject: str, html: str) -> int:
            return 0

    class Broken:
        def rows(self, today, tz, fetch=True):  # type: ignore[no-untyped-def]
            raise RuntimeError("boom")

    now = 1_797_800_000
    plain = SheetService(DB(tmp_path / "a.db"), Fixed(), Mail(), "America/Los_Angeles", lambda: now).current()
    broken = SheetService(DB(tmp_path / "b.db"), Fixed(), Mail(), "America/Los_Angeles", lambda: now, Broken()).current()
    assert broken.cfg == plain.cfg
