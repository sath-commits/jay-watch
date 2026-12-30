"""Audio conversion with ffmpeg, both ways, and a small WAV header reader.

WhatsApp voice notes are Ogg/Opus. The watch plays and records 16 kHz mono
WAV (IMA ADPCM to play, 16-bit PCM or IMA ADPCM when it records).
"""

from __future__ import annotations

import logging
import re
import shutil
import struct
import subprocess
from dataclasses import dataclass
from pathlib import Path

log = logging.getLogger("audio")

MAX_SECONDS = 60
SAMPLE_RATE = 16000
ADPCM_BLOCK = 1024  # bytes per IMA ADPCM block (2041 samples); it is in the WAV header as block align
OPUS_BITRATE = "24k"
FFMPEG_TIMEOUT = 60

WAVE_PCM = 0x0001
WAVE_IMA_ADPCM = 0x0011


class AudioError(Exception):
    pass


@dataclass(frozen=True)
class WavInfo:
    format: int  # 1 PCM, 0x11 IMA ADPCM
    channels: int
    rate: int
    bits: int
    seconds: float
    size: int


def ffmpeg_available() -> bool:
    return shutil.which("ffmpeg") is not None


def wav_info(data: bytes) -> WavInfo:
    """Read a WAV header. Raises AudioError if this is not a WAV file."""
    if len(data) < 12 or data[0:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise AudioError("not a WAV file")
    fmt: tuple[int, ...] | None = None
    fact_samples: int | None = None
    data_bytes: int | None = None
    pos = 12
    while pos + 8 <= len(data):
        chunk, size = data[pos:pos + 4], struct.unpack_from("<I", data, pos + 4)[0]
        body = pos + 8
        if chunk == b"fmt " and size >= 16 and body + 16 <= len(data):
            fmt = struct.unpack_from("<HHIIHH", data, body)
        elif chunk == b"fact" and size >= 4 and body + 4 <= len(data):
            fact_samples = struct.unpack_from("<I", data, body)[0]
        elif chunk == b"data":
            data_bytes = min(size, len(data) - body)
            break
        pos = body + size + (size & 1)
    if fmt is None or data_bytes is None:
        raise AudioError("WAV file without fmt or data")
    tag, channels, rate, byte_rate, _align, bits = fmt
    if rate <= 0 or channels <= 0:
        raise AudioError("WAV file with a bad header")
    if tag == WAVE_PCM and bits > 0:
        seconds = data_bytes / (rate * channels * bits / 8)
    elif fact_samples:
        seconds = fact_samples / rate
    elif byte_rate > 0:
        seconds = data_bytes / byte_rate
    else:
        raise AudioError("WAV file with a bad header")
    return WavInfo(tag, channels, rate, bits, seconds, len(data))


def _run(args: list[str]) -> str:
    """Run ffmpeg. Returns its log (never the audio)."""
    if not ffmpeg_available():
        raise AudioError("ffmpeg is not installed")
    try:
        done = subprocess.run(["ffmpeg", "-nostdin", "-hide_banner", "-y", *args], capture_output=True,
                              timeout=FFMPEG_TIMEOUT, check=False)
    except subprocess.TimeoutExpired as e:
        raise AudioError("ffmpeg took too long") from e
    text = done.stderr.decode("utf-8", "replace")
    if done.returncode != 0:
        lines = [line for line in text.strip().splitlines() if line.strip()]
        raise AudioError("ffmpeg failed: " + (lines[-1][:200] if lines else f"exit {done.returncode}"))
    return text


def _source_seconds(ffmpeg_log: str) -> float | None:
    m = re.search(r"Duration: (\d+):(\d+):(\d+(?:\.\d+)?)", ffmpeg_log)
    return int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3)) if m else None


def _fix_adpcm_byte_rate(path: Path) -> None:
    """ffmpeg writes the PCM figure into the header's average bytes per second.

    Put the real IMA ADPCM rate there (sample rate x block align / samples per
    block), so a player that trusts the header gets the length right.
    """
    with path.open("r+b") as f:
        head = f.read(40)
        if len(head) < 40 or head[0:4] != b"RIFF" or head[12:16] != b"fmt ":
            return
        tag, _channels, rate, _byte_rate, align, _bits, extra, per_block = struct.unpack_from("<HHIIHHHH", head, 20)
        if tag != WAVE_IMA_ADPCM or extra < 2 or per_block == 0:
            return
        f.seek(28)
        f.write(struct.pack("<I", round(rate * align / per_block)))


def to_mp3(src: Path, dst: Path) -> None:
    """For an email: every mail app plays MP3, and iPhones do not all play Ogg."""
    _run(["-i", str(src), "-ac", "1", "-c:a", "libmp3lame", "-b:a", "48k", str(dst)])


def to_watch_wav(src: Path, dst: Path) -> tuple[WavInfo, bool]:
    """Any audio file -> 16 kHz mono IMA ADPCM WAV, at most 60 s.

    Returns the result's header and whether the source was longer and got cut.
    """
    text = _run(["-i", str(src), "-t", str(MAX_SECONDS), "-vn", "-map_metadata", "-1",
                 "-ac", "1", "-ar", str(SAMPLE_RATE), "-c:a", "adpcm_ima_wav",
                 "-block_size", str(ADPCM_BLOCK), "-fflags", "+bitexact", "-f", "wav", str(dst)])
    _fix_adpcm_byte_rate(dst)
    info = wav_info(dst.read_bytes())
    if info.seconds <= 0:
        raise AudioError("the audio is empty")
    source = _source_seconds(text)
    return info, bool(source and source > MAX_SECONDS + 0.5)


def to_ogg_opus(src: Path, dst: Path) -> None:
    """The watch's WAV -> Ogg/Opus, mono, 16 kHz in, voice bitrate: a WhatsApp voice note."""
    _run(["-i", str(src), "-t", str(MAX_SECONDS), "-vn", "-map_metadata", "-1",
          "-ac", "1", "-ar", str(SAMPLE_RATE), "-c:a", "libopus", "-b:a", OPUS_BITRATE,
          "-application", "voip", "-f", "ogg", str(dst)])
    if not dst.exists() or dst.stat().st_size == 0:
        raise AudioError("ffmpeg wrote no audio")
