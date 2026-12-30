"""A watch registers its own key while a parent holds the window open."""

from __future__ import annotations

from typing import Any, Callable

from .conftest import ADMIN, NOW, WATCH, Harness

NEW_KEY = "k" * 43
WATCH_ID = "0123456789ab"


def _sync(h: Harness, key: str) -> int:
    body: dict[str, Any] = {"v": 1, "dev": "watch-206", "fw": "0.1.0", "t": NOW, "epoch": 1, "seq": 0, "ev": []}
    return h.client.post("/v1/sync", json=body, headers={"X-Watch-Key": key}).status_code


def test_enroll_needs_an_open_window(harness: Harness) -> None:
    refused = harness.client.post("/v1/enroll", json={"id": WATCH_ID, "key": NEW_KEY})
    assert refused.status_code == 403
    assert _sync(harness, NEW_KEY) == 401


def test_enroll_once_then_the_key_works(harness: Harness) -> None:
    assert harness.client.post("/admin/enroll").status_code == 401
    opened = harness.client.post("/admin/enroll?minutes=5", headers=ADMIN).json()
    assert opened == {"ok": 1, "until": NOW + 300}
    assert harness.client.get("/admin/state", headers=ADMIN).json()["enroll_open"] is True

    first = harness.client.post("/v1/enroll", json={"id": WATCH_ID, "key": NEW_KEY})
    assert (first.status_code, first.json()) == (200, {"ok": 1})
    # The window closes with the first watch.
    second = harness.client.post("/v1/enroll", json={"id": "000000000001", "key": "z" * 43})
    assert second.status_code == 403

    assert _sync(harness, NEW_KEY) == 200
    assert _sync(harness, "z" * 43) == 401
    assert _sync(harness, WATCH["X-Watch-Key"]) == 200   # the built-in key still works
    state = harness.client.get("/admin/state", headers=ADMIN).json()
    assert state["enrolled"] == [{"id": WATCH_ID, "t": NOW}] and state["enroll_open"] is False
    # Only the hash is stored.
    rows = harness.ctx.db.query("SELECT sha FROM watchkey")
    assert len(rows) == 1 and NEW_KEY not in rows[0]["sha"] and len(rows[0]["sha"]) == 64


def test_enroll_window_runs_out(harness: Harness) -> None:
    harness.client.post("/admin/enroll?minutes=1", headers=ADMIN)
    harness.clock.advance(61)
    assert harness.client.post("/v1/enroll", json={"id": WATCH_ID, "key": NEW_KEY}).status_code == 403


def test_enroll_refuses_bad_input(harness: Harness) -> None:
    harness.client.post("/admin/enroll", headers=ADMIN)
    for body in ({"id": "nothex", "key": NEW_KEY}, {"id": WATCH_ID, "key": "short"},
                 {"id": WATCH_ID, "key": "has space " * 5}, {"id": WATCH_ID}, [1, 2]):
        assert harness.client.post("/v1/enroll", json=body).status_code == 400
    assert harness.client.post("/v1/enroll", content=b"not json").status_code == 400
    # Bad tries do not use up the window.
    assert harness.client.post("/v1/enroll", json={"id": WATCH_ID, "key": NEW_KEY}).status_code == 200


def test_unenroll_forgets_the_key(harness: Harness) -> None:
    harness.client.post("/admin/enroll", headers=ADMIN)
    harness.client.post("/v1/enroll", json={"id": WATCH_ID, "key": NEW_KEY})
    gone = harness.client.delete(f"/admin/enroll?id={WATCH_ID}", headers=ADMIN).json()
    assert gone == {"ok": 1, "removed": 1}
    assert _sync(harness, NEW_KEY) == 401


def test_enrolled_key_works_without_a_built_in_key(make_harness: Callable[..., Harness]) -> None:
    h = make_harness(watch_key="")
    h.client.post("/admin/enroll", headers=ADMIN)
    assert h.client.post("/v1/enroll", json={"id": WATCH_ID, "key": NEW_KEY}).status_code == 200
    assert _sync(h, NEW_KEY) == 200
    assert _sync(h, "") == 401
