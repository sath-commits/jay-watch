"""The watch's log can be read back: the battery curve and the replayed day."""

from __future__ import annotations

from typing import Any

from .conftest import ADMIN, NOW, WATCH, Harness


def _sync(h: Harness, events: list[list[Any]]) -> None:
    body: dict[str, Any] = {"v": 1, "dev": "watch-206", "fw": "0.1.0", "t": NOW, "epoch": 1, "seq": 0, "ev": events}
    assert h.client.post("/v1/sync", json=body, headers=WATCH).status_code == 200


def test_events_need_the_admin_key(harness: Harness) -> None:
    assert harness.client.get("/admin/events").status_code == 401


def test_events_come_back_by_kind_oldest_first(harness: Harness) -> None:
    _sync(harness, [
        [NOW - 600, "bat", 4100, 90, 0],
        [NOW - 500, "rpl", 10, 4100, 90],
        [NOW - 100, "rpl", 11, 4010, 82],
        [NOW - 50, "bat", 4005, 82, 0],
    ])
    marks = harness.client.get("/admin/events?kind=rpl", headers=ADMIN).json()
    assert marks == {"ok": 1, "n": 2, "ev": [[NOW - 500, "rpl", 10, 4100, 90], [NOW - 100, "rpl", 11, 4010, 82]]}
    both = harness.client.get("/admin/events?kind=rpl,bat&limit=3", headers=ADMIN).json()
    assert [e[1] for e in both["ev"]] == ["rpl", "rpl", "bat"]   # the newest three
    assert harness.client.get("/admin/events?hours=1", headers=ADMIN).json()["n"] == 4
