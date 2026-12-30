#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Set up one watch over its USB cable, without a secret ever being typed or shown.

  setup.py PORT enroll SERVER_URL WATCH_ID
      Makes a new random key for this watch, registers it with the family
      server and stores it on the watch. A parent must have opened the
      server's enrol window first (POST /admin/enroll with the admin key);
      the window closes with the first watch. WATCH_ID is the watch's
      Wi-Fi address as 12 hex digits, for example 0123456789ab.

  setup.py PORT tts SDKCONFIG
      Copies the TTS server's address and key (CONFIG_MUSE_LOCAL_TTS_URL and
      _KEY in an untracked sdkconfig file) to the watch, so Muse speaks its
      replies whatever build the watch runs. Takes effect at the next start.

  setup.py PORT send LINE [LINE ...]
      Sends console lines (">watch", ">watch_awake=1", "w", ...) and prints
      the answers.

The port is opened with DTR and RTS raised and left raised, so the watch is
not restarted. Needs pyserial; `curl` does the one HTTPS request.
"""
import json
import re
import secrets
import subprocess
import sys
import termios
import time

import serial


def open_port(port):
    s = serial.Serial()
    s.port = port
    s.baudrate = 115200
    s.timeout = 0.2
    s.write_timeout = 2.0
    s.open()
    attrs = termios.tcgetattr(s.fd)
    attrs[2] &= ~termios.HUPCL
    termios.tcsetattr(s.fd, termios.TCSANOW, attrs)
    return s


def read_for(s, secs, until=None):
    end = time.time() + secs
    got = b""
    while time.time() < end:
        got += s.read(4096)
        if until and until in got:
            break
    return got.decode("utf-8", "replace")


def ask(s, line, answer, secs=4.0):
    """Sends one console line; returns the watch's answer line, or ''."""
    s.reset_input_buffer()
    s.write((line + "\n").encode())
    text = read_for(s, secs, answer.encode())
    for row in text.splitlines():
        if row.startswith(answer):
            return row.strip()
    return ""


def enroll(s, server, watch_id):
    if not re.fullmatch(r"[0-9a-f]{12}", watch_id):
        sys.exit("WATCH_ID must be 12 hex digits, lower case")
    if not ask(s, ">watch", "@watch "):
        sys.exit("the watch did not answer on the console")
    key = secrets.token_urlsafe(32)
    body = json.dumps({"id": watch_id, "key": key})
    done = subprocess.run(
        ["curl", "-sS", "-o", "/dev/null", "-w", "%{http_code}", "-X", "POST", server.rstrip("/") + "/v1/enroll",
         "-H", "Content-Type: application/json", "--data", "@-"],
        input=body, capture_output=True, text=True)
    status = done.stdout.strip()
    if status != "200":
        sys.exit("the server refused (HTTP %s): is the enrol window open?" % (status or done.stderr.strip()))
    answer = ask(s, ">watch_key=" + key, "@watch_key")
    if answer != "@watch_key ok":
        sys.exit("the server took the key but the watch did not (%s): open the window and run this again"
                 % (answer or "no answer"))
    print("enrolled: the watch has its key (%d characters, not shown)" % len(key))


def tts(s, path):
    url = key = ""
    with open(path) as f:
        for line in f:
            m = re.match(r'CONFIG_MUSE_LOCAL_TTS_(URL|KEY)="([^"]*)"', line.strip())
            if m and m.group(1) == "URL":
                url = m.group(2)
            elif m:
                key = m.group(2)
    if not url:
        sys.exit("no CONFIG_MUSE_LOCAL_TTS_URL in that file")
    for line, name in ((">watch_tts=" + url, "@watch_tts "), (">watch_tts_key=" + key, "@watch_tts_key ")):
        answer = ask(s, line, name)
        if not answer.endswith(" ok"):
            sys.exit("the watch refused: %s" % (answer or "no answer (does this firmware know >watch_tts?)"))
    print("TTS address and key stored (not shown); restart the watch to use them")


def send(s, lines):
    for line in lines:
        s.write(line.encode() if len(line) == 1 else (line + "\n").encode())
        text = read_for(s, 2.5)
        text = re.sub(r"\x1b\[[0-9;]*m", "", text)
        text = re.sub(r"mgst_[A-Za-z0-9_\-]+", "mgst_***", text)
        for row in text.splitlines():
            if "link.heartbeat" not in row and row.strip():
                print(row)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    s = open_port(sys.argv[1])
    what, args = sys.argv[2], sys.argv[3:]
    if what == "enroll" and len(args) == 2:
        enroll(s, args[0], args[1])
    elif what == "tts" and len(args) == 1:
        tts(s, args[0])
    elif what == "send" and args:
        send(s, args)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
