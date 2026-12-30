"""SQLite storage: one connection in WAL mode, guarded by a lock."""

from __future__ import annotations

import sqlite3
import threading
from contextlib import contextmanager
from pathlib import Path
from typing import Any, Iterator, Sequence

SCHEMA = """
CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS device (
  dev TEXT PRIMARY KEY, epoch INTEGER NOT NULL DEFAULT 0, last_sync_at INTEGER,
  fw TEXT, bat_mv INTEGER, bat_pct INTEGER, bat_state INTEGER,
  cfg_rev TEXT, watch_t INTEGER, msg INTEGER);
CREATE TABLE IF NOT EXISTS event (
  dev TEXT NOT NULL, epoch INTEGER NOT NULL, seq INTEGER NOT NULL,
  t INTEGER NOT NULL, kind TEXT NOT NULL, a INTEGER NOT NULL, b INTEGER NOT NULL,
  c TEXT NOT NULL, rx INTEGER NOT NULL, ts INTEGER NOT NULL,
  PRIMARY KEY (dev, epoch, seq));
CREATE INDEX IF NOT EXISTS event_ts ON event (ts);
CREATE TABLE IF NOT EXISTS name (
  kind TEXT NOT NULL, id INTEGER NOT NULL, n TEXT NOT NULL, seen INTEGER NOT NULL,
  PRIMARY KEY (kind, id));
CREATE TABLE IF NOT EXISTS message (
  id INTEGER PRIMARY KEY AUTOINCREMENT, parent INTEGER NOT NULL, t INTEGER NOT NULL,
  s INTEGER NOT NULL, n INTEGER NOT NULL, path TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS bonus (
  seq INTEGER PRIMARY KEY AUTOINCREMENT, day TEXT NOT NULL, n INTEGER NOT NULL,
  why TEXT NOT NULL, t INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS voice (
  id INTEGER PRIMARY KEY AUTOINCREMENT, parent INTEGER NOT NULL, s INTEGER NOT NULL,
  t INTEGER NOT NULL, path TEXT NOT NULL, state TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS parent (
  id INTEGER PRIMARY KEY, last_inbound_at INTEGER, last_template_at INTEGER);
CREATE TABLE IF NOT EXISTS outbox (
  id INTEGER PRIMARY KEY AUTOINCREMENT, parent INTEGER NOT NULL, kind TEXT NOT NULL,
  body TEXT NOT NULL DEFAULT '', path TEXT NOT NULL DEFAULT '',
  created_at INTEGER NOT NULL, state TEXT NOT NULL, wamid TEXT,
  attempts INTEGER NOT NULL DEFAULT 0, next_try_at INTEGER NOT NULL DEFAULT 0,
  last_error TEXT, sent_at INTEGER);
CREATE INDEX IF NOT EXISTS outbox_state ON outbox (state, parent, id);
CREATE TABLE IF NOT EXISTS wa_seen (wamid TEXT PRIMARY KEY, t INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS email (
  id INTEGER PRIMARY KEY AUTOINCREMENT, created_at INTEGER NOT NULL,
  subject TEXT NOT NULL, html TEXT NOT NULL, state TEXT NOT NULL,
  attempts INTEGER NOT NULL DEFAULT 0, last_error TEXT, sent_at INTEGER,
  attach TEXT NOT NULL DEFAULT '', who TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS firmware (
  dev TEXT NOT NULL, ver TEXT NOT NULL, n INTEGER NOT NULL, sha TEXT NOT NULL,
  uploaded_at INTEGER NOT NULL, PRIMARY KEY (dev, ver));
CREATE TABLE IF NOT EXISTS watchkey (
  id TEXT PRIMARY KEY, sha TEXT NOT NULL, t INTEGER NOT NULL);
"""


class DB:
    def __init__(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.RLock()
        self._con = sqlite3.connect(str(path), check_same_thread=False, isolation_level=None)
        self._con.row_factory = sqlite3.Row
        self._con.execute("PRAGMA journal_mode=WAL")
        self._con.execute("PRAGMA synchronous=NORMAL")
        self._con.execute("PRAGMA busy_timeout=5000")
        self._con.executescript(SCHEMA)
        have = {r["name"] for r in self._con.execute("PRAGMA table_info(email)")}
        for column in ("attach", "who"):
            if column not in have:
                self._con.execute(f"ALTER TABLE email ADD COLUMN {column} TEXT NOT NULL DEFAULT ''")

    def close(self) -> None:
        with self._lock:
            self._con.close()

    def execute(self, sql: str, params: Sequence[Any] = ()) -> sqlite3.Cursor:
        with self._lock:
            return self._con.execute(sql, params)

    def query(self, sql: str, params: Sequence[Any] = ()) -> list[sqlite3.Row]:
        with self._lock:
            return self._con.execute(sql, params).fetchall()

    def one(self, sql: str, params: Sequence[Any] = ()) -> sqlite3.Row | None:
        with self._lock:
            row: sqlite3.Row | None = self._con.execute(sql, params).fetchone()
            return row

    @contextmanager
    def tx(self) -> Iterator[None]:
        """A write transaction. Other threads wait for the lock."""
        with self._lock:
            self._con.execute("BEGIN IMMEDIATE")
            try:
                yield
            except BaseException:
                self._con.execute("ROLLBACK")
                raise
            self._con.execute("COMMIT")

    # Small key/value store for state that must survive a restart.
    def get(self, key: str, default: str | None = None) -> str | None:
        row = self.one("SELECT v FROM kv WHERE k=?", (key,))
        return row["v"] if row else default

    def put(self, key: str, value: str) -> None:
        self.execute(
            "INSERT INTO kv (k, v) VALUES (?, ?) ON CONFLICT(k) DO UPDATE SET v=excluded.v",
            (key, value),
        )

    def delete(self, key: str) -> None:
        self.execute("DELETE FROM kv WHERE k=?", (key,))
