"""Daily words: one Tamil and one English word per local date, with the
pick-the-meaning options, and the Tamil word as a `W8` picture.

Everything is decided by the date alone, so a day's words never change and
the server needs no state for them.
"""

from __future__ import annotations

import hashlib
import json
import logging
import struct
from dataclasses import dataclass
from datetime import date
from pathlib import Path
from typing import Any

from PIL import Image, ImageDraw, ImageFont, features

log = logging.getLogger("words")

BUNDLE = Path(__file__).resolve().parent.parent
FONT_PATH = BUNDLE / "fonts" / "NotoSansTamil-Bold.ttf"
WORDS_TA = BUNDLE / "data" / "words_ta.json"
WORDS_EN = BUNDLE / "data" / "words_en.json"

MAX_W = 320
MAX_H = 100
MARGIN = 2
FONT_SIZE = 66  # the size a word starts at; long words shrink to fit
MIN_FONT_SIZE = 16
RECENT_GAP = 30  # days before a word may come back, across the end of a pass
IMG_SUFFIX = ".a8"


@dataclass(frozen=True)
class Word:
    word: str
    meaning: str
    latin: str = ""


def raqm_available() -> bool:
    """Tamil needs complex text shaping, which Pillow does through libraqm."""
    return bool(features.check("raqm"))


def load_tamil(path: Path = WORDS_TA) -> list[Word]:
    return [Word(w["ta"], w["en"], w["r"]) for w in json.loads(path.read_text(encoding="utf-8"))]


def load_english(path: Path = WORDS_EN) -> list[Word]:
    return [Word(w["w"], w["d"]) for w in json.loads(path.read_text(encoding="utf-8"))]


def _h(*parts: object) -> int:
    text = "|".join(str(p) for p in parts)
    return int.from_bytes(hashlib.sha256(text.encode("utf-8")).digest()[:8], "big")


def _raw_order(count: int, salt: str, cycle: int) -> list[int]:
    return sorted(range(count), key=lambda i: (_h(salt, cycle, i), i))


def _cycle_order(count: int, salt: str, cycle: int) -> list[int]:
    """A fixed shuffle of 0..count-1 for one pass through the list.

    A plain shuffle could show a word at the end of one pass and again at the
    start of the next. So the words that closed the previous pass are moved out
    of the opening of this one: a word never comes back within RECENT_GAP days.
    Only the opening and the middle of a pass are touched, so each pass still
    ends as its plain shuffle does and the rule needs no memory of older passes.
    """
    order = _raw_order(count, salt, cycle)
    gap = min(RECENT_GAP, count // 4)
    if gap == 0:
        return order
    recent = set(_raw_order(count, salt, cycle - 1)[-gap:])
    spare = (p for p in range(gap, count - gap) if order[p] not in recent)
    for position in range(gap):
        if order[position] in recent:
            other = next(spare)
            order[position], order[other] = order[other], order[position]
    return order


def pick_index(count: int, day: date, salt: str) -> int:
    """Which word of a list belongs to a day: no repeats until the list is used up."""
    cycle, position = divmod(day.toordinal(), count)
    return _cycle_order(count, salt, cycle)[position]


def options(words: list[Word], index: int, day: date, salt: str) -> tuple[list[str], int]:
    """Three meanings and the index of the right one. The two wrong ones come from the same list."""
    right = words[index].meaning
    others = sorted((i for i in range(len(words)) if i != index and words[i].meaning.lower() != right.lower()),
                    key=lambda i: (_h(salt, "o", day.isoformat(), i), i))
    wrong: list[str] = []
    for i in others:
        if words[i].meaning.lower() not in (w.lower() for w in wrong):
            wrong.append(words[i].meaning)
        if len(wrong) == 2:
            break
    answer = _h(salt, "a", day.isoformat()) % 3
    out = wrong[:]
    out.insert(answer, right)
    return out, answer


def picture_name(word: str) -> str:
    digest = hashlib.sha256(f"{word}|{FONT_PATH.name}|{FONT_SIZE}|{MAX_W}x{MAX_H}".encode("utf-8")).hexdigest()
    return f"ta-{digest[:6]}{IMG_SUFFIX}"


def _draw(word: str, size: int, layout: ImageFont.Layout) -> Image.Image:
    font = ImageFont.truetype(str(FONT_PATH), size, layout_engine=layout)
    kwargs: dict[str, Any] = {"language": "ta"} if layout == ImageFont.Layout.RAQM else {}
    pad = size
    width = int(font.getlength(word, **kwargs)) + 2 * pad
    canvas = Image.new("L", (max(width, 1), size * 3), 0)
    ImageDraw.Draw(canvas).text((pad, pad), word, fill=255, font=font, **kwargs)
    box = canvas.getbbox()
    return canvas.crop(box) if box else Image.new("L", (1, 1), 0)


def render_word(word: str, layout: ImageFont.Layout = ImageFont.Layout.RAQM) -> tuple[int, int, bytes]:
    """Draw a word as coverage bytes, trimmed tight with a 2 px margin, within MAX_W x MAX_H (the watch accepts up to 354 x 120)."""
    inner_w, inner_h = MAX_W - 2 * MARGIN, MAX_H - 2 * MARGIN
    size = FONT_SIZE
    glyphs = _draw(word, size, layout)
    if glyphs.width > inner_w or glyphs.height > inner_h:
        scale = min(inner_w / glyphs.width, inner_h / glyphs.height)
        size = max(int(size * scale), MIN_FONT_SIZE)
        glyphs = _draw(word, size, layout)
        while (glyphs.width > inner_w or glyphs.height > inner_h) and size > MIN_FONT_SIZE:
            size -= 1
            glyphs = _draw(word, size, layout)
    if glyphs.width > inner_w or glyphs.height > inner_h:
        glyphs = glyphs.crop((0, 0, min(glyphs.width, inner_w), min(glyphs.height, inner_h)))
    out = Image.new("L", (glyphs.width + 2 * MARGIN, glyphs.height + 2 * MARGIN), 0)
    out.paste(glyphs, (MARGIN, MARGIN))
    return out.width, out.height, out.tobytes()


def encode_w8(width: int, height: int, coverage: bytes) -> bytes:
    return b"W8" + struct.pack("<HHH", width, height, 0) + coverage


def decode_w8(blob: bytes) -> tuple[int, int, bytes]:
    if blob[:2] != b"W8":
        raise ValueError("not a W8 picture")
    width, height, _zero = struct.unpack_from("<HHH", blob, 2)
    return width, height, blob[8:]


class Words:
    def __init__(self, cache_dir: Path, use_tamil: bool = False) -> None:
        self.use_tamil = use_tamil
        self.cache_dir = cache_dir
        self.tamil = load_tamil()
        self.english = load_english()
        self.raqm = raqm_available()
        self._by_name = {picture_name(w.word): w.word for w in self.tamil}
        self._day: tuple[date, dict[str, Any]] | None = None
        if use_tamil and not self.raqm:
            log.error("words: Pillow has no raqm text shaping, so Tamil words are left out. "
                      "Install libraqm and libfribidi (the Dockerfile does).")

    def picture(self, name: str) -> bytes | None:
        """The W8 picture for a name, from the disk cache or drawn now. None if unknown."""
        if not name.endswith(IMG_SUFFIX):
            name += IMG_SUFFIX  # the name is also accepted without its suffix
        word = self._by_name.get(name)
        if word is None or not self.raqm:
            return None
        path = self.cache_dir / name
        if path.exists():
            return path.read_bytes()
        blob = encode_w8(*render_word(word))
        self.cache_dir.mkdir(parents=True, exist_ok=True)
        tmp = path.with_suffix(".tmp")
        tmp.write_bytes(blob)
        tmp.replace(path)
        return blob

    def for_day(self, day: date) -> dict[str, Any]:
        """Today's words in the shape docs/protocol.md gives."""
        if self._day and self._day[0] == day:
            return self._day[1]
        entries: list[dict[str, Any]] = []
        if self.use_tamil and self.raqm:
            index = pick_index(len(self.tamil), day, "ta")
            word = self.tamil[index]
            name = picture_name(word.word)
            blob = self.picture(name)
            assert blob is not None
            width, height, _ = decode_w8(blob)
            meanings, answer = options(self.tamil, index, day, "ta")
            entries.append({"l": "ta", "w": word.word, "r": word.latin, "img": name,
                            "iw": width, "ih": height, "o": meanings, "a": answer})
        index = pick_index(len(self.english), day, "en")
        meanings, answer = options(self.english, index, day, "en")
        entries.append({"l": "en", "w": self.english[index].word, "o": meanings, "a": answer})
        result = {"day": day.isoformat(), "w": entries}
        self._day = (day, result)
        return result
