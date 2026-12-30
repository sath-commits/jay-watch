"""Audio conversion and POST /v1/voice (the watch's voice message to a parent)."""

from __future__ import annotations

import io
import math
import struct
import subprocess
import wave
from pathlib import Path

import pytest

from app import audio

from .conftest import PARENT2_PHONE, PARENT1_PHONE, NOW, PHONE_ID, WATCH, Harness

needs_ffmpeg = pytest.mark.skipif(not audio.ffmpeg_available(), reason="ffmpeg is not installed")


def pcm_wav(seconds: float = 2.0, rate: int = 16000) -> bytes:
    """A 16 kHz mono 16-bit PCM WAV of a tone, as the watch records it."""
    out = io.BytesIO()
    with wave.open(out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", int(12000 * math.sin(i * 2 * math.pi * 440 / rate)))
                               for i in range(int(seconds * rate))))
    return out.getvalue()


def test_wav_header_reader() -> None:
    info = audio.wav_info(pcm_wav(2.0))
    assert (info.format, info.channels, info.rate, info.bits) == (audio.WAVE_PCM, 1, 16000, 16)
    assert abs(info.seconds - 2.0) < 0.01
    for junk in (b"", b"RIFF", b"OggS" + bytes(40), b"RIFF\x00\x00\x00\x00WAVEjunk"):
        with pytest.raises(audio.AudioError):
            audio.wav_info(junk)


@needs_ffmpeg
def test_real_ffmpeg_both_ways(tmp_path: Path) -> None:
    source = tmp_path / "in.wav"
    source.write_bytes(pcm_wav(2.5))

    ogg = tmp_path / "out.ogg"
    audio.to_ogg_opus(source, ogg)
    assert ogg.read_bytes()[:4] == b"OggS" and b"OpusHead" in ogg.read_bytes()[:200]
    probe = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_name,channels,sample_rate",
                            "-of", "csv=p=0", str(ogg)], capture_output=True, text=True, check=True)
    assert probe.stdout.strip().startswith("opus,48000,1")  # Opus always reports 48 kHz

    wav = tmp_path / "watch.wav"
    info, cut = audio.to_watch_wav(ogg, wav)
    assert cut is False
    assert (info.format, info.channels, info.rate) == (audio.WAVE_IMA_ADPCM, 1, 16000)
    assert 2.4 < info.seconds < 2.7
    data = wav.read_bytes()
    assert info.size == len(data)
    assert struct.unpack_from("<H", data, 32)[0] == audio.ADPCM_BLOCK  # block align, as documented
    samples_per_block = struct.unpack_from("<H", data, 38)[0]
    assert samples_per_block == 2041
    assert struct.unpack_from("<I", data, 28)[0] == round(16000 * 1024 / 2041)  # the true bytes per second
    assert data[40:44] == b"fact" and data[52:56] == b"data"  # the audio starts at byte 60: fmt, fact, data
    assert b"LIST" not in data  # no metadata chunk for the watch to skip


@needs_ffmpeg
def test_a_long_voice_note_is_cut_at_sixty_seconds(tmp_path: Path) -> None:
    long = tmp_path / "long.ogg"
    subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                    "sine=frequency=300:duration=75", "-c:a", "libopus", "-b:a", "16k", str(long)], check=True)
    info, cut = audio.to_watch_wav(long, tmp_path / "cut.wav")
    assert cut is True
    assert 59.5 < info.seconds <= 60.2
    assert info.size < 500_000  # about 8 kB a second


@needs_ffmpeg
def test_garbage_audio_is_an_error_not_a_crash(tmp_path: Path) -> None:
    junk = tmp_path / "junk"
    junk.write_bytes(b"this is not audio at all" * 10)
    with pytest.raises(audio.AudioError):
        audio.to_watch_wav(junk, tmp_path / "out.wav")


@needs_ffmpeg
def test_voice_from_the_watch_reaches_the_chosen_parent_as_a_voice_note(harness: Harness) -> None:
    harness.ctx.db.execute("UPDATE parent SET last_inbound_at=? WHERE id=2", (NOW,))
    response = harness.client.post("/v1/voice?to=2&s=2", headers=WATCH, content=pcm_wav(2.0))
    assert (response.status_code, response.json()) == (200, {"ok": 1})

    upload = [r for r in harness.net.requests if r.url.path.endswith("/media")]
    assert len(upload) == 1 and upload[0].url.path.endswith(f"/{PHONE_ID}/media")
    body = upload[0].content
    assert b'name="messaging_product"\r\n\r\nwhatsapp' in body and b'name="type"\r\n\r\naudio/ogg' in body
    assert b"Content-Type: audio/ogg" in body and b"OggS" in body and b"OpusHead" in body
    (sent,) = harness.net.wa_sent
    assert sent["to"] == PARENT2_PHONE and sent["type"] == "audio"
    assert sent["audio"] == {"id": "media-up-1", "voice": True}
    assert harness.net.wa_of_type("audio", PARENT1_PHONE) == []


@needs_ffmpeg
def test_adpcm_from_the_watch_is_accepted_and_waits_when_the_window_is_closed(harness: Harness, tmp_path: Path) -> None:
    source = tmp_path / "pcm.wav"
    source.write_bytes(pcm_wav(1.5))
    adpcm = tmp_path / "adpcm.wav"
    audio.to_watch_wav(source, adpcm)
    response = harness.client.post("/v1/voice?to=1&s=2", headers=WATCH, content=adpcm.read_bytes())
    assert response.json() == {"ok": 1}
    assert [m["type"] for m in harness.net.wa_sent] == ["template"]  # Dad has to reply first
    assert harness.ctx.db.one("SELECT kind, state FROM outbox")["state"] == "queued"
    harness.clock.advance(300)
    harness.parent_writes(PARENT1_PHONE)
    assert [m["type"] for m in harness.net.wa_sent] == ["template", "audio", "text"]


def test_voice_upload_checks(harness: Harness, monkeypatch: pytest.MonkeyPatch) -> None:
    c = harness.client
    good = pcm_wav(0.2)
    assert c.post("/v1/voice?to=3&s=1", headers=WATCH, content=good).status_code == 400
    assert c.post("/v1/voice?s=1", headers=WATCH, content=good).status_code == 400
    assert c.post("/v1/voice?to=1&s=x", headers=WATCH, content=good).status_code == 400
    assert c.post("/v1/voice?to=1&s=1", headers=WATCH, content=b"OggS not a wav").status_code == 400
    assert c.post("/v1/voice?to=1&s=1", headers=WATCH, content=bytes(2_600_000)).status_code == 413
    assert harness.ctx.db.one("SELECT COUNT(*) AS n FROM voice")["n"] == 0


def test_the_answer_does_not_wait_for_conversion_and_a_failure_is_told(harness: Harness,
                                                                      monkeypatch: pytest.MonkeyPatch) -> None:
    harness.ctx.db.execute("UPDATE parent SET last_inbound_at=? WHERE id=1", (NOW,))

    def broken(src: Path, dst: Path) -> None:
        raise audio.AudioError("ffmpeg is not installed")

    monkeypatch.setattr(audio, "to_ogg_opus", broken)
    response = harness.client.post("/v1/voice?to=1&s=1", headers=WATCH, content=pcm_wav(0.5))
    assert response.json() == {"ok": 1}  # stored: the watch is not held up
    assert harness.ctx.db.one("SELECT state FROM voice")["state"] == "failed"
    assert harness.net.wa_texts(PARENT1_PHONE) == [
        "Your child sent you a voice message from the watch, but it could not be converted."]
