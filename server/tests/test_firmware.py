"""Firmware hosting and the once-a-day OTA answer."""

from __future__ import annotations

import hashlib

import pytest

from app.firmware import FirmwareError, is_newer, parse_app_desc, version_key

from .conftest import ADMIN, WATCH, Harness, firmware_image


def upload(h: Harness, ver: str, image: bytes):  # type: ignore[no-untyped-def]
    return h.client.post(f"/v1/fw/watch-206?ver={ver}", headers=ADMIN, content=image)


def test_version_compare_is_numeric_and_dotted() -> None:
    assert is_newer("1.0.10", "1.0.9") and is_newer("1.1", "1.0.99") and is_newer("2", "1.9.9")
    assert not is_newer("1.0.4", "1.0.4") and not is_newer("1.0", "1.0.0") and not is_newer("1.0.3", "1.0.4")
    assert version_key("v1.2.3") == (1, 2, 3) and version_key("1.0.0") == version_key("1")
    assert version_key("1.0.4-dirty") is None and version_key("") is None and version_key("../1") is None
    assert not is_newer("1.0.5", "dev")  # an unreadable running version is never offered an update


def test_app_description_is_read_from_the_image() -> None:
    desc = parse_app_desc(firmware_image("1.0.4"))
    assert (desc.version, desc.project_name) == ("1.0.4", "jay-watch")
    for junk in (b"", b"\xE9" + bytes(100), bytes(400), b"\xE9" + bytes(400)):
        with pytest.raises(FirmwareError):
            parse_app_desc(junk)


def test_upload_checks_and_download(harness: Harness) -> None:
    image = firmware_image("1.0.4")
    ok = upload(harness, "1.0.4", image)
    sha = hashlib.sha256(image).hexdigest()
    assert (ok.status_code, ok.json()) == (200, {"ok": 1, "ver": "1.0.4", "n": len(image), "sha": sha})

    wrong_project = upload(harness, "1.0.5", firmware_image("1.0.5", project="muse-speaker"))
    assert wrong_project.status_code == 400 and "muse-speaker" in wrong_project.json()["err"]
    assert upload(harness, "1.0.5", b"not an image").status_code == 400
    assert upload(harness, "1.0.5", bytes(4096)).status_code == 400
    mismatch = upload(harness, "1.0.5", firmware_image("1.0.6"))
    assert mismatch.status_code == 400 and "1.0.6" in mismatch.json()["err"]
    same = upload(harness, "1.0.4", image)
    assert same.status_code == 409 and "not newer" in same.json()["err"]
    assert upload(harness, "1.0.3", firmware_image("1.0.3")).status_code == 409
    assert upload(harness, "latest", firmware_image("latest")).status_code == 400
    assert harness.client.post("/v1/fw/speaker?ver=9.9.9", headers=ADMIN, content=image).status_code == 404
    assert upload(harness, "1.0.10", firmware_image("1.0.10", size=8192)).status_code == 200  # 10 is above 9 and 4

    got = harness.client.get("/v1/fw/watch-206/1.0.4.bin", headers=WATCH)
    assert got.status_code == 200 and got.content == image
    assert got.headers["content-length"] == str(len(image))
    assert harness.client.get("/v1/fw/watch-206/1.0.4.bin", headers=ADMIN).status_code == 401  # watch key only
    assert harness.client.get("/v1/fw/watch-206/9.9.9.bin", headers=WATCH).status_code == 404
    assert harness.client.get("/v1/fw/speaker/1.0.4.bin", headers=WATCH).status_code == 404
    assert harness.client.get("/v1/fw/watch-206/1.0.4", headers=WATCH).status_code == 404
    assert harness.client.get("/admin/state", headers=ADMIN).json()["firmware"] == "1.0.10"


def test_sync_offers_the_newest_build_only_when_asked_and_newer(harness: Harness) -> None:
    assert "ota" not in harness.sync(ota=1, fw="1.0.0")  # nothing stored yet
    old, new = firmware_image("1.0.3"), firmware_image("1.0.4", size=6000)
    assert upload(harness, "1.0.3", old).status_code == 200
    assert upload(harness, "1.0.4", new).status_code == 200
    offer = {"ver": "1.0.4", "n": 6000, "sha": hashlib.sha256(new).hexdigest()}
    out = harness.sync(ota=1, fw="1.0.0")
    assert out["ota"] == offer and list(out["ota"]) == ["ver", "n", "sha"]
    assert list(out)[-1] == "ota"
    assert "ota" not in harness.sync(fw="1.0.0")  # not the once-a-day check
    assert "ota" not in harness.sync(ota=0, fw="1.0.0")
    assert "ota" not in harness.sync(ota=1, fw="1.0.4")  # already on it
    assert "ota" not in harness.sync(ota=1, fw="1.0.5")  # ahead of the server
    assert "ota" not in harness.sync(ota=1, fw="1.0.0", dev="speaker")  # firmware is for watch-206 only
    assert harness.sync(ota=1, fw="1.0.3")["ota"] == offer


def test_firmware_survives_a_restart(harness: Harness) -> None:
    image = firmware_image("2.0.0")
    upload(harness, "2.0.0", image)
    harness.restart()
    assert harness.sync(ota=1, fw="1.9.9")["ota"]["ver"] == "2.0.0"
    assert harness.client.get("/v1/fw/watch-206/2.0.0.bin", headers=WATCH).content == image
