FROM python:3.12-slim

# ffmpeg converts voice messages both ways.
# libfribidi0, libharfbuzz0b and libraqm0 give Pillow its "raqm" layout, the
# complex text shaping Tamil needs (Pillow's wheel loads FriBiDi at run time).
RUN apt-get update \
 && apt-get install -y --no-install-recommends ffmpeg libfribidi0 libharfbuzz0b libraqm0 \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /srv
COPY requirements.txt .
RUN pip install --no-cache-dir -r requirements.txt \
 && python -c "from PIL import features; assert features.check('raqm'), 'Pillow has no raqm shaping'" \
 && ffmpeg -hide_banner -encoders | grep -q libopus \
 && ffmpeg -hide_banner -encoders | grep -q libmp3lame \
 && ffmpeg -hide_banner -encoders | grep -q adpcm_ima_wav

COPY app ./app
COPY fonts ./fonts
COPY data/words_ta.json data/words_en.json data/sheet_default.json ./data/

# Railway mounts the volume at /data and sets PORT.
ENV DATA_DIR=/data PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1
EXPOSE 8000
CMD ["python", "-m", "app"]
