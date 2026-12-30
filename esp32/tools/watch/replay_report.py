#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Turn the replayed day's battery marks into the table of a modelled day.

  replay_report.py SERVER_URL ADMIN_KEY_FILE [--hours 48] [--capacity 250]

The watch logs an "rpl" event at the start and end of every row of the
replayed day (plat/w_replay.c, started with ">watch_replay=night" and a pulled
cable). This reads them back from the server (GET /admin/events) and prints,
per row: how long it ran, the percent and millivolts it took, and the current
that drop means for a cell of --capacity mAh.

How rough: the gauge reports whole percents, so a row that takes 5 % is good
to about one part in five, and the capacity itself is a guess until one full
discharge has been timed. The key is read from the file and never printed.
"""
import argparse
import json
import sys
import urllib.request

ROWS = {1: "Screen on, normal screens", 2: "Screen on, Snake", 3: "Talking to Muse", 4: "Syncs",
        5: "Reminder cards", 6: "Voice messages and buzzes", 7: "Sleep"}
UNIT = {1: "screens shown", 2: "seconds played", 3: "turns answered", 4: "syncs that worked",
        5: "cards", 6: "rounds", 7: ""}


def fetch(url, key, hours):
    req = urllib.request.Request(f"{url.rstrip('/')}/admin/events?kind=rpl&hours={hours}&limit=5000",
                                 headers={"X-Admin-Key": key})
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.load(r)["ev"]


def rows_of(events):
    """The last complete run: start and end marks paired per row."""
    runs, cur = [], {}
    for t, _kind, a, b, c in events:
        row, phase = divmod(a, 10)
        if row == 1 and phase == 0 and cur:
            runs.append(cur)
            cur = {}
        slot = cur.setdefault(row, {"hourly": []})
        if phase == 0:
            slot["start"] = (t, b, c)
        elif phase == 1:
            slot["end"] = (t, b, c)
        elif phase == 2:
            slot["count"] = b
        elif phase == 3:
            slot["hourly"].append((t, b, c))
        elif phase == 4:
            slot["work_s"] = b
    if cur:
        runs.append(cur)
    return runs[-1] if runs else {}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("server")
    ap.add_argument("key_file")
    ap.add_argument("--hours", type=int, default=48)
    ap.add_argument("--capacity", type=float, default=250.0, help="usable cell capacity in mAh (a guess until measured)")
    args = ap.parse_args()
    with open(args.key_file) as f:
        key = f.read().strip()
    run = rows_of(fetch(args.server, key, args.hours))
    if not run:
        print("no replay marks on the server yet")
        return 1
    print(f"capacity assumed: {args.capacity:.0f} mAh\n")
    print("| Row | Ran | Battery | Drop | Current (rough) | What ran |")
    print("|---|---|---|---|---|---|")
    for row in sorted(run):
        r = run[row]
        if "start" not in r or "end" not in r:
            print(f"| {ROWS.get(row, row)} | not finished | | | | |")
            continue
        (t0, mv0, p0), (t1, mv1, p1) = r["start"], r["end"]
        # The end mark comes after a dark rest; the work itself took work_s.
        mins = r.get("work_s", t1 - t0) / 60
        drop = p0 - p1
        ma = drop / 100 * args.capacity / (mins / 60) if mins > 0 else 0
        lo = max(drop - 1, 0) / 100 * args.capacity / (mins / 60) if mins > 0 else 0
        hi = (drop + 1) / 100 * args.capacity / (mins / 60) if mins > 0 else 0
        what = f"{r['count']} {UNIT[row]}" if "count" in r and UNIT.get(row) else ""
        print(f"| {ROWS.get(row, row)} | {mins:.0f} min | {p0} % to {p1} %, {mv0} to {mv1} mV | {drop} % | "
              f"{ma:.1f} mA ({lo:.1f} to {hi:.1f}) | {what} |")
    return 0


if __name__ == "__main__":
    sys.exit(main())
