"""Daily words and the Tamil word pictures."""

from __future__ import annotations

import re
from datetime import date, timedelta
from pathlib import Path
from typing import Callable

from PIL import ImageFont, features

from app import words as W
from app.config import Settings

from .conftest import WATCH, Harness, at

DAY = date(2026, 12, 16)


def test_word_lists_are_big_enough_and_clean() -> None:
    tamil, english = W.load_tamil(), W.load_english()
    assert len(tamil) >= 120 and len(english) >= 150
    for words in (tamil, english):
        assert len({w.word for w in words}) == len(words)
        assert len({w.meaning.lower() for w in words}) == len(words)  # so a distractor is never also right
        assert all(w.word.strip() == w.word and w.meaning and len(w.meaning) <= 28 for w in words)
    for w in tamil:
        assert all("\u0b80" <= ch <= "\u0bff" for ch in w.word), w.word  # Tamil script only
        assert re.fullmatch(r"[a-z]+", w.latin), w.latin
    assert all(re.fullmatch(r"[a-z]+", w.word) for w in english)


def test_words_are_fixed_for_a_day_and_differ_across_days(tmp_path: Path) -> None:
    one, two = W.Words(tmp_path / "a", True), W.Words(tmp_path / "b", True)
    assert one.for_day(DAY) == two.for_day(DAY) == one.for_day(DAY)
    seen_ta, seen_en = set(), set()
    for i in range(30):
        today = one.for_day(DAY + timedelta(days=i))
        assert today["day"] == (DAY + timedelta(days=i)).isoformat()
        seen_ta.add(today["w"][0]["w"])
        seen_en.add(today["w"][1]["w"])
    assert len(seen_ta) == 30 and len(seen_en) == 30


def test_no_word_repeats_until_the_list_is_used_up() -> None:
    for count, salt in ((len(W.load_tamil()), "ta"), (len(W.load_english()), "en"), (7, "x")):
        start = date.fromordinal((DAY.toordinal() // count) * count)  # the first day of a pass
        picks = [W.pick_index(count, start + timedelta(days=i), salt) for i in range(count)]
        assert sorted(picks) == list(range(count))
        following = [W.pick_index(count, start + timedelta(days=count + i), salt) for i in range(count)]
        assert sorted(following) == list(range(count)) and following != picks
        assert following[0] != picks[-1]  # not the same word two days running


def test_a_word_does_not_come_back_within_a_month_even_across_passes() -> None:
    for count, salt in ((len(W.load_tamil()), "ta"), (len(W.load_english()), "en")):
        last_seen: dict[int, int] = {}
        for i in range(count * 6):
            index = W.pick_index(count, DAY + timedelta(days=i), salt)
            if index in last_seen:
                assert i - last_seen[index] > W.RECENT_GAP
            last_seen[index] = i


def test_distractors_come_from_the_same_list_and_never_equal_the_answer() -> None:
    for words, salt in ((W.load_tamil(), "ta"), (W.load_english(), "en")):
        meanings = {w.meaning for w in words}
        positions = set()
        for i in range(400):
            day = DAY + timedelta(days=i)
            index = W.pick_index(len(words), day, salt)
            opts, answer = W.options(words, index, day, salt)
            assert W.options(words, index, day, salt) == (opts, answer)
            assert len(opts) == 3 and len(set(opts)) == 3 and set(opts) <= meanings
            assert opts[answer] == words[index].meaning
            positions.add(answer)
        assert positions == {0, 1, 2}  # the right answer moves around


def test_raqm_shaping_is_active() -> None:
    assert features.check("raqm"), "Pillow needs libraqm (and libfribidi) for Tamil"
    assert W.raqm_available()
    # கொ is க followed by the vowel sign ொ, whose left half must be drawn before the க.
    shaped = W.render_word("கொடு", ImageFont.Layout.RAQM)
    unshaped = W.render_word("கொடு", ImageFont.Layout.BASIC)
    assert shaped != unshaped
    font = ImageFont.truetype(str(W.FONT_PATH), 64, layout_engine=ImageFont.Layout.RAQM)
    basic = ImageFont.truetype(str(W.FONT_PATH), 64, layout_engine=ImageFont.Layout.BASIC)
    # க் is one cluster when shaped (the dot sits on the letter): it is narrower than two separate glyphs.
    assert font.getlength("க்", language="ta") < basic.getlength("க்")


def test_every_tamil_word_fits_the_picture_box() -> None:
    for word in W.load_tamil():
        width, height, coverage = W.render_word(word.word)
        assert 0 < width <= 354 and 0 < height <= 120, word.word
        assert len(coverage) == width * height
        rows = [coverage[y * width:(y + 1) * width] for y in range(height)]
        # Trimmed tight with a 2 px margin: rows and columns 0-1 are clear, row and column 2 are not.
        assert not any(rows[0]) and not any(rows[1]) and not any(rows[-1]) and not any(rows[-2])
        assert any(rows[2]) and any(rows[-3])
        assert not any(r[0] or r[1] or r[-1] or r[-2] for r in rows)
        assert any(r[2] for r in rows) and any(r[-3] for r in rows)
        assert max(coverage) == 255


def test_w8_picture_format_and_disk_cache(harness: Harness) -> None:
    words = harness.sync()["words"]
    tamil = words["w"][0]
    assert re.fullmatch(r"ta-[0-9a-f]{6}\.a8", tamil["img"])
    assert tamil["img"] == W.picture_name(tamil["w"])
    response = harness.client.get(f"/v1/word/{tamil['img']}", headers=WATCH)
    blob = response.content
    assert response.status_code == 200
    assert blob[0:2] == b"W8"
    width, height = int.from_bytes(blob[2:4], "little"), int.from_bytes(blob[4:6], "little")
    assert (width, height) == (tamil["iw"], tamil["ih"]) and width <= 354 and height <= 120
    assert blob[6:8] == b"\0\0"
    assert len(blob) == 8 + width * height
    assert 0 in blob[8:] and 255 in blob[8:]

    cached = harness.ctx.words.cache_dir / tamil["img"]
    assert cached.read_bytes() == blob
    cached.write_bytes(b"W8" + bytes(6))  # the cache is what is served
    assert harness.client.get(f"/v1/word/{tamil['img']}", headers=WATCH).content == b"W8" + bytes(6)

    bare = tamil["img"].removesuffix(".a8")  # the name also works without its suffix
    assert harness.client.get(f"/v1/word/{bare}", headers=WATCH).status_code == 200
    for unknown in ("ta-000000.a8", "nothing", "..%2Fwatch.db"):
        assert harness.client.get(f"/v1/word/{unknown}", headers=WATCH).status_code == 404


def test_any_days_picture_can_be_fetched_after_a_restart(harness: Harness) -> None:
    yesterday = harness.ctx.words.for_day(DAY - timedelta(days=1))["w"][0]
    for file in harness.ctx.words.cache_dir.glob("*"):
        file.unlink()
    harness.restart()
    got = harness.client.get(f"/v1/word/{yesterday['img']}", headers=WATCH)
    assert got.status_code == 200 and len(got.content) == 8 + yesterday["iw"] * yesterday["ih"]


def test_words_follow_the_local_date_not_utc(harness: Harness) -> None:
    harness.clock.now = at(2026, 12, 16, 23, 59, 0)  # already the 17th in UTC
    assert harness.sync()["words"]["day"] == "2026-12-16"
    harness.clock.advance(60)
    assert harness.sync(words="2026-12-16")["words"]["day"] == "2026-12-17"


def test_the_tamil_word_is_off_unless_asked_for(make_harness: Callable[..., Harness]) -> None:
    assert [w["l"] for w in make_harness(tamil_words=False).sync()["words"]["w"]] == ["en"]
    assert Settings.from_env({}).tamil_words is False
    assert Settings.from_env({"TAMIL_WORDS": "1"}).tamil_words is True
