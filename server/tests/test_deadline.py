"""The deadline fallback: the watch is out of reach when the must-do deadline passes."""

from __future__ import annotations

from typing import Callable

from app import notify, scheduler

from .conftest import PARENT2_PHONE, PARENT1_PHONE, STARTING_FIXTURE, Harness, at

# The full fixture's deadline is 6:30 PM. Wednesday 16 December 2026 has four must-dos.


def open_windows(h: Harness) -> None:
    for parent in (1, 2):
        h.ctx.db.execute("UPDATE parent SET last_inbound_at=? WHERE id=?", (h.clock.now, parent))


def test_the_parents_are_told_once_ten_minutes_after_the_deadline(harness: Harness) -> None:
    ids = harness.ids()
    harness.clock.now = at(2026, 12, 16, 15, 42)
    harness.sync(seq=0, ev=[[at(2026, 12, 16, 15, 30), "done", ids["Homework"], 0, 0],
                            [at(2026, 12, 16, 15, 31), "done", ids["Put toys away"], 0, 0],
                            [at(2026, 12, 16, 15, 32), "undo", ids["Put toys away"]],
                            [at(2026, 12, 15, 16, 0), "done", ids["Put shoes away"], 0, 0]])  # yesterday
    open_windows(harness)
    harness.clock.now = at(2026, 12, 16, 18, 39, 59)
    scheduler.tick(harness.ctx)
    assert harness.net.wa_sent == []  # not yet ten minutes past
    harness.clock.now = at(2026, 12, 16, 18, 40)
    scheduler.tick(harness.ctx)
    expected = ("The watch hasn't checked in since 3:42 PM. Still open then: Read a few pages, "
                "Put toys away, Put shoes away.")
    assert harness.net.wa_texts(PARENT1_PHONE) == [expected] and harness.net.wa_texts(PARENT2_PHONE) == [expected]
    for minutes in (1, 2, 60, 300):
        harness.clock.now = at(2026, 12, 16, 18, 40) + minutes * 60
        scheduler.tick(harness.ctx)
    harness.restart()
    scheduler.tick(harness.ctx)
    assert len(harness.net.wa_sent) == 2  # once, also across a restart


def test_days_are_respected_and_an_older_sync_is_named_with_its_day(harness: Harness) -> None:
    harness.clock.now = at(2026, 12, 14, 20, 0)  # Monday evening: the last sync
    harness.sync()
    open_windows(harness)
    harness.clock.now = at(2026, 12, 15, 18, 45)  # Tuesday: no Read a few pages that day
    assert notify.deadline_fallback(harness.ctx) is True
    assert harness.net.wa_texts(PARENT1_PHONE) == [
        "The watch hasn't checked in since Mon 8:00 PM. Still open then: Homework, Put toys away, "
        "Put shoes away."]


def test_no_message_when_the_watch_synced_after_the_deadline(harness: Harness) -> None:
    open_windows(harness)
    harness.clock.now = at(2026, 12, 16, 18, 31)
    harness.sync()  # in reach after the deadline: its own `dl` event would speak
    harness.clock.now = at(2026, 12, 16, 18, 45)
    scheduler.tick(harness.ctx)
    assert harness.net.wa_sent == []


def test_no_message_when_everything_is_done_or_a_dl_event_is_known(harness: Harness) -> None:
    ids = harness.ids()
    open_windows(harness)
    harness.clock.now = at(2026, 12, 16, 16, 0)
    names = ("Homework", "Read a few pages", "Put toys away", "Put shoes away")
    harness.sync(seq=0, ev=[[harness.clock.now - 60, "done", ids[n], 0, 0] for n in names])
    harness.clock.now = at(2026, 12, 16, 18, 45)
    assert notify.deadline_fallback(harness.ctx) is False

    harness.clock.now = at(2026, 12, 17, 16, 0)  # Thursday: nothing done, but a `dl` event is on record
    harness.sync(seq=10, ev=[])
    harness.ctx.db.execute(
        "INSERT INTO event (dev, epoch, seq, t, kind, a, b, c, rx, ts) VALUES ('watch-206', 0, 99, ?, 'dl', 3, 0, '[]', ?, ?)",
        (at(2026, 12, 17, 18, 30),) * 3)
    harness.clock.now = at(2026, 12, 17, 18, 45)
    assert notify.deadline_fallback(harness.ctx) is False
    assert harness.net.wa_sent == []


def test_no_message_before_any_sync_or_without_a_deadline(harness: Harness,
                                                          make_harness: Callable[..., Harness]) -> None:
    open_windows(harness)
    harness.clock.now = at(2026, 12, 16, 19, 0)
    assert notify.deadline_fallback(harness.ctx) is False  # no watch has ever synced
    harness.stop()
    h = make_harness(sheet_fixture=str(STARTING_FIXTURE))  # the starting rows set no deadline
    h.sync()
    h.clock.now = at(2026, 12, 16, 23, 0)
    assert notify.deadline_fallback(h.ctx) is False
    assert h.net.wa_sent == []
    harness.start()


def test_the_fallback_waits_in_the_outbox_when_the_window_is_closed(harness: Harness) -> None:
    harness.clock.now = at(2026, 12, 16, 12, 0)
    harness.sync()
    harness.clock.now = at(2026, 12, 16, 18, 41)
    scheduler.tick(harness.ctx)
    assert [m["type"] for m in harness.net.wa_sent] == ["template", "template"]
    assert harness.ctx.wa.pending() == 2
