"""Firmware hosting for the watch: image checks, storage, version compare."""

from __future__ import annotations

import hashlib
import re
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from .config import BOARD_ID, PROJECT_NAME
from .db import DB

ESP_IMAGE_MAGIC = 0xE9
APP_DESC_MAGIC = 0xABCD5432
APP_DESC_OFFSET = 32  # 24-byte image header + 8-byte segment header
APP_DESC_SIZE = 256
MAX_IMAGE_BYTES = 16 * 1024 * 1024
KEEP_VERSIONS = 3

_VERSION = re.compile(r"^v?(\d+(?:\.\d+){0,3})$")


class FirmwareError(Exception):
    def __init__(self, reason: str, status: int = 400) -> None:
        super().__init__(reason)
        self.reason = reason
        self.status = status


@dataclass(frozen=True)
class AppDesc:
    version: str
    project_name: str


@dataclass(frozen=True)
class Build:
    ver: str
    n: int
    sha: str


def version_key(version: str) -> tuple[int, ...] | None:
    """'1.0.4' -> (1, 0, 4). None when the text is not a dotted number."""
    m = _VERSION.match((version or "").strip())
    if not m:
        return None
    parts = [int(p) for p in m.group(1).split(".")]
    while len(parts) > 1 and parts[-1] == 0:
        parts.pop()  # 1.0 and 1.0.0 are the same version
    return tuple(parts)


def is_newer(candidate: str, than: str) -> bool:
    a, b = version_key(candidate), version_key(than)
    return a is not None and b is not None and a > b


def _cstr(raw: bytes) -> str:
    return raw.split(b"\0", 1)[0].decode("utf-8", "replace")


def parse_app_desc(image: bytes) -> AppDesc:
    """Read esp_app_desc_t from an ESP-IDF app image."""
    if len(image) < APP_DESC_OFFSET + APP_DESC_SIZE or image[0] != ESP_IMAGE_MAGIC:
        raise FirmwareError("not an ESP-IDF app image")
    if struct.unpack_from("<I", image, APP_DESC_OFFSET)[0] != APP_DESC_MAGIC:
        raise FirmwareError("the image has no app description")
    desc = image[APP_DESC_OFFSET:APP_DESC_OFFSET + APP_DESC_SIZE]
    return AppDesc(version=_cstr(desc[16:48]), project_name=_cstr(desc[48:80]))


class FirmwareStore:
    def __init__(self, db: DB, root: Path, clock: Callable[[], int]) -> None:
        self.db = db
        self.root = root
        self.clock = clock

    def path(self, ver: str) -> Path:
        return self.root / BOARD_ID / f"{ver}.bin"

    def newest(self) -> Build | None:
        best: Build | None = None
        for row in self.db.query("SELECT ver, n, sha FROM firmware WHERE dev=?", (BOARD_ID,)):
            key = version_key(row["ver"])
            if key is not None and (best is None or key > version_key(best.ver)):  # type: ignore[operator]
                best = Build(row["ver"], row["n"], row["sha"])
        return best

    def get(self, ver: str) -> Build | None:
        row = self.db.one("SELECT ver, n, sha FROM firmware WHERE dev=? AND ver=?", (BOARD_ID, ver))
        return Build(row["ver"], row["n"], row["sha"]) if row and self.path(ver).exists() else None

    def offer(self, running: str) -> Build | None:
        """The newest build, if it is newer than the version the watch runs."""
        newest = self.newest()
        if newest and is_newer(newest.ver, running) and self.path(newest.ver).exists():
            return newest
        return None

    def upload(self, ver: str, image: bytes) -> Build:
        if version_key(ver) is None:
            raise FirmwareError("ver must be a dotted number like 1.0.4")
        ver = ver.strip().lstrip("v")
        if len(image) > MAX_IMAGE_BYTES:
            raise FirmwareError("the image is too large", 413)
        desc = parse_app_desc(image)
        if desc.project_name != PROJECT_NAME:
            raise FirmwareError(f'the image is for project "{desc.project_name}", not "{PROJECT_NAME}"')
        if version_key(desc.version) != version_key(ver):
            raise FirmwareError(f'the image says version "{desc.version}" but ver is "{ver}"')
        newest = self.newest()
        if newest and not is_newer(ver, newest.ver):
            raise FirmwareError(f"{ver} is not newer than the stored {newest.ver}", 409)
        build = Build(ver, len(image), hashlib.sha256(image).hexdigest())
        path = self.path(ver)
        path.parent.mkdir(parents=True, exist_ok=True)
        tmp = path.with_suffix(".tmp")
        tmp.write_bytes(image)
        tmp.replace(path)
        self.db.execute(
            "INSERT INTO firmware (dev, ver, n, sha, uploaded_at) VALUES (?, ?, ?, ?, ?) "
            "ON CONFLICT(dev, ver) DO UPDATE SET n=excluded.n, sha=excluded.sha, uploaded_at=excluded.uploaded_at",
            (BOARD_ID, ver, build.n, build.sha, self.clock()))
        self._prune()
        return build

    def _prune(self) -> None:
        rows = self.db.query("SELECT ver FROM firmware WHERE dev=?", (BOARD_ID,))
        versions = sorted((r["ver"] for r in rows), key=lambda v: version_key(v) or (), reverse=True)
        for old in versions[KEEP_VERSIONS:]:
            self.path(old).unlink(missing_ok=True)
            self.db.execute("DELETE FROM firmware WHERE dev=? AND ver=?", (BOARD_ID, old))
