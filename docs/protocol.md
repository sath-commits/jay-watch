# Watch and server protocol

The contract between the watch firmware (`esp32/components/watch`) and the
family server (`server/`). Both sides are written against this file. Change it
first, then the code.

All requests are HTTPS to the server's Railway URL. JSON is compact (short
keys, no whitespace), because every byte is radio time.

## Auth

| Header | Who sends it | Checked against |
|---|---|---|
| `X-Watch-Key` | the watch, on every `/v1/*` request | env `WATCH_KEY` |
| `X-Admin-Key` | CI and admin calls | env `ADMIN_KEY` |

A wrong or missing key gets `401` with an empty body. Keys never appear in
logs.

## One Wi-Fi session per sync

A sync is, in order, over one TLS connection (HTTP keep-alive):

1. `POST /v1/sync` (always)
2. `GET /v1/word/<name>` for a Tamil word picture the watch does not have yet
3. `GET /v1/msg/<id>` for each pending voice message
4. `GET /v1/fw/watch-206/<ver>.bin` only when an update is offered and the
   watch is on the charger above 50%

The watch then closes the connection and turns Wi-Fi off.

## POST /v1/sync

Request:

```json
{"v":1,"dev":"watch-206","fw":"1.0.0","t":1766189520,
 "cfg":"a1b2c3d4","words":"2026-12-19","msg":17,"bon":3,
 "bat":[3920,71,0],"ota":1,
 "seq":1289,"ev":[[1766189000,"done",101,0,0],[1766189100,"pn",1,4,1]]}
```

| Key | Meaning |
|---|---|
| `v` | protocol version, 1 |
| `dev` | board id. The server serves firmware only for this id |
| `fw` | running firmware version |
| `t` | watch clock, UTC seconds. 0 if the clock was never set |
| `cfg` | revision of the config the watch holds, `""` for none |
| `words` | day of the words the watch holds, `""` for none |
| `msg` | highest voice message id the watch has stored |
| `bon` | number of the last bonus the watch was given. Builds before the Bonus tab do not send it and are not sent any |
| `bat` | millivolts, percent, state (0 on battery, 1 charging, 2 full) |
| `ota` | present and 1 when this sync is an update check: once a day, and when it goes on the charger |
| `pw` | optional, text for the server's log: minutes since it left the charger, the gauge then and now, and in percent of that time: screen off, allowed to sleep, really asleep, busy; wakes an hour; the two things that kept it awake longest; then wakes an hour since the last sync, those sleeps by kind (ended by a pin; under 0.1 s; under 0.9 s; about 1 s; longer), whether the CPU powers down in sleep, and free internal RAM in KB (now, largest block, lowest ever) |
| `seq` | sequence number of the first event in `ev` |
| `ev` | events, oldest first, numbered `seq`, `seq+1`, ... |

Response:

```json
{"now":1766189523,"off":-28800,"dst":[1773568800,-25200],"ack":1291,
 "cfg":{...},"words":{...},
 "msgs":[{"id":18,"from":2,"t":1766187600,"s":8,"n":64044}],
 "bon":[[4,3,"Helped a friend"]],
 "ota":{"ver":"1.0.4","n":1843200,"sha":"<64 hex>"}}
```

| Key | Meaning |
|---|---|
| `now` | server clock, UTC seconds. The watch sets its clock chip from it |
| `off` | local time minus UTC, in seconds, right now |
| `dst` | optional: the next change of `off` as `[utc_seconds, new_off]`, so the watch stays right while offline |
| `ack` | the first event number the server has not stored. The watch drops everything below it |
| `cfg` | the config, only when its `rev` differs from the request's `cfg` |
| `words` | today's words, only when the day differs from the request's `words` |
| `msgs` | voice messages with id above the request's `msg`, oldest first, at most 5 |
| `bon` | bonus peanuts from the Sheet numbered above the request's `bon`, oldest first, at most 5: `[number, peanuts, what she did]`; 0 peanuts is a free treat, only a card; one for the games (`30 more minutes of games`) has a fourth value, the minutes to add to today's game time. Absent when there are none. The watch saves the number together with the peanuts, so one that is sent twice counts once |
| `ota` | only when `ota` was 1 in the request and a newer version for `dev` exists |

Events are idempotent: the server stores each event number once and ignores a
repeat. `ack` is always at least the request's `seq` plus the number of events
it accepted.

### Events

`[t, kind, a, b, c]` with `t` in UTC seconds. Missing trailing numbers are 0.

| kind | a | b | c | Notes |
|---|---|---|---|---|
| `done` | activity id | minutes (0 for a tick) | 1 if by timer | a Must do or Practice item finished |
| `undo` | activity id | | | a tick taken back the same day |
| `read` | activity id | minutes | | a Track only timer finished |
| `pn` | change (+1, -1, -N) | balance after | reason: 1 earned, 2 fed Jay, 3 ticket, 4 undo, 5 a bonus from a parent | peanut ledger |
| `tkt` | reward id | peanuts spent | | **urgent**: a ticket was bought |
| `dl` | number of open must-dos | | list of open activity ids | **urgent**: the must-do deadline passed with items open |
| `tre` | album number | treasure index 0-11 | | Jay brought a treasure |
| `egg` | week as yyyyww | unlock id | id of the treat in it, 0 for none | **urgent**: the weekly quest hatched |
| `rem` | activity id, -1 wake-up, -2 bedtime | 0 shown, 1 Start, 2 In 10 minutes, 3 timed out | | reminder card |
| `stp` | steps in the hour | active minutes in the hour | | logged on the hour |
| `slp` | sleep start, UTC seconds | sleep end, UTC seconds | | from movement, logged in the morning |
| `bat` | millivolts | percent | state | every 10 minutes |
| `snk` | seconds played | | | one session of Snake or the maze |
| `mth` | level 1-5 | correct of 10 | seconds taken | one math round |
| `wrd` | word index | 1 right, 0 wrong | | word of the day |
| `vm` | 1 Dad, 2 Mom | seconds | | a voice message was sent |
| `msg` | message id | 1 played | | an incoming message was heard |
| `sys` | code | value | | 1 boot (value: reset reason), 2 update installed, 3 update rolled back (value for both: the version, 0.1.10 as 10010; builds before 10 sent 0.1.6 as 106), 4 failed syncs since the last good one, 5 Wi-Fi connect time in ms, 6 awake seconds since last sync, 7 radio seconds since last sync. A maze session of 3 s or more sends three, for tuning the tilt from afar (tilt in thousandths of g): 8 (value: how far the watch was tipped on average; extra: the most), 9 (where "level" was taken, down and right of flat), 10 (value: gravity on the screen's own axis at level, a check of the sensor's scale; extra: frames a second times 10). 11: a parent chose Start fresh. 12: steps are being counted, once per start (value: the motion chip's revision number; extra: the rate in use x 1000 + samples in the first reading; 2000 and up: no samples at any rate, so no steps) |
| `rpl` | row x 10 + phase | millivolts, or a count | percent | developer only: the replayed day (`plat/w_replay.c`). Rows 1 screens, 2 Snake, 3 Muse, 4 syncs, 5 cards, 6 voice and buzz, 7 sleep. Phase 0 start, 1 end (after a dark rest), 2 a count of what ran, 3 an hourly reading, 4 seconds the row was at work |

Urgent events make the watch sync at once instead of waiting for the hourly
sync. The server sends the WhatsApp message when it stores a `tkt`, a `dl` or an `egg` with a treat.

### Config

```json
{"rev":"a1b2c3d4",
 "act":[{"id":101,"n":"Homework","g":0,"k":0,"m":0,"d":127,"at":-1,"wk":0},
        {"id":105,"n":"Piano","g":1,"k":1,"m":20,"d":127,"at":1020,"wk":5}],
 "rew":[{"id":201,"n":"20 min YouTube","p":5,"we":0,"mx":0,"fx":0},
        {"id":205,"n":"10 more minutes of games","p":3,"we":0,"mx":0,"fx":10}],
 "tt":[[1,535,"Morning meeting"],[1,570,"Math"]],
 "cd":[["Your birthday",20270501]],
 "egg":[{"id":301,"n":"Chocolate","fx":0}],
 "set":{"qs":[510,930],"qsd":31,"qb":[1200,390],"wake":390,"bed":1200,
        "dl":1110,"rest":1,"bri":0,"scr":5,"snk":10,"mth":0}}
```

Times of day are minutes after midnight, local time. Day sets are bit masks:
bit 0 Monday to bit 6 Sunday (127 is every day, 31 is Monday to Friday).

`act`, in Sheet order:

| Key | Meaning |
|---|---|
| `id` | stable number made from the name, 1 to 65535. A renamed row is a new activity |
| `n` | name, at most 28 characters |
| `g` | group: 0 Must do, 1 Practice, 2 Track only |
| `k` | kind: 0 Tick, 1 Timer |
| `m` | timer minutes, 0 for a tick |
| `d` | days it shows |
| `at` | reminder time, -1 for none |
| `wk` | weekly target, 0 for none. At most 3 activities carry one |

`rew`: `p` peanuts, `we` 1 for weekend only, `mx` most per week (0 for no
limit), `fx` extra game minutes the ticket grants, for Snake and the maze (0 for an
ordinary ticket; the server sets it for a number of minutes "of games" or a
name with "Snake" and a number of minutes).

`tt`: `[day 1-7 (Monday is 1), start, name]`, sorted by day then start. The Sheet's Timetable rows, plus the next seven days of the family calendar when the server has one (each weekday is then one date).

`cd`: `[name, yyyymmdd]`, past dates left out.

`egg`: the treats a weekly egg can hold, in turn, with `fx` as in `rew`. Absent when the Sheet lists none.

`set`: `qs` school quiet hours `[start, end]` on days `qsd`; `qb` bedtime quiet
hours, which are also the night (no syncs, dimmest screen, sleep logged); `wake` and `bed` alarms (-1 for off); `dl` must-do deadline (-1 for
off); `rest` rest days a week; `bri` brightness 0 Low, 1 Mid, 2 High; `scr`
screen timeout in seconds; `snk` game minutes a day, Snake and the maze
together; `mth` math level, 0 for Auto or 1 to 5; `mus` 1 when her talks with Muse go to a side chat, absent for the main one. Quiet hours that are not set come as `[-1,-1]`.

Limits the watch relies on: at most 24 activities, 12 rewards, 60 timetable
rows, 8 countdowns, 12 egg treats. The server reports extra rows by email and leaves them
out.

### Words

```json
{"day":"2026-12-19","w":[
 {"l":"ta","w":"பறவை","r":"paravai","img":"ta-3fa2c1.a8","iw":300,"ih":96,
  "o":["Bird","Tree","River"],"a":0},
 {"l":"en","w":"curious","o":["Wanting to know more","Very tired","Full of food"],"a":0}]}
```

`l` language, `w` the word, `r` how to say it in Latin letters (Tamil only),
`o` three meanings, `a` the index of the right one. The watch's text engine
cannot shape Tamil (vowel signs must be reordered and joined), so a Tamil word
comes with a picture: `img` is its name, `iw` by `ih` its size.

## GET /v1/word/<name>

A Tamil word as a picture. Body:

| Bytes | Content |
|---|---|
| 0-1 | `W8` |
| 2-3 | width, little endian |
| 4-5 | height, little endian |
| 6-7 | 0 |
| 8.. | width x height bytes of coverage (0 clear, 255 solid), rows top to bottom |

At most 320 wide and 100 high. The watch tints it pink.

## Voice messages

`GET /v1/msg/<id>` returns the message as a WAV file: 16 kHz, mono, IMA ADPCM
(`audio/wav`). `n` in the sync response is its size in bytes, `s` its length
in seconds, `from` 1 for Dad and 2 for Mom. Messages are capped at 60
seconds. The WAV the server makes has a 60 byte header (audio starts at byte
60), blocks of 1024 bytes and 2041 samples in each block. The watch's decoder
reads the block size from the header and does not assume it.

`POST /v1/voice?to=1&s=8` sends one from the watch. Body: a WAV file, 16 kHz
mono, 16-bit PCM or IMA ADPCM. Response `{"ok":1}` once the server has stored
it; delivery to WhatsApp happens after that and does not hold the watch.

## Firmware

`GET /v1/fw/watch-206/<ver>.bin` (watch key) returns the image. The watch
checks its size, its SHA-256 against `sha` from the sync response, and the
board id inside the image before it installs.

`POST /v1/fw/watch-206?ver=1.0.4` (admin key) uploads a build. Body: the
`.bin`. The server computes the SHA-256, refuses an image whose embedded
project name is not `jay-watch`, and refuses a version that is not newer
than the newest stored one. The speaker's firmware lives on a different
server and URL and is never served here.

The embedded version must also equal `ver`. An update is offered in a sync
only to `dev` `watch-206`.

## Errors

`/v1/sync` answers 401 for a wrong key, 400 for a body it cannot read and 413
for one over its size limit. `msgs` is always present in the answer, as an
empty list when there is nothing waiting.

## Health

`GET /healthz` returns `{"ok":1}` with no auth.

## A watch gets its key

A watch can carry the server's built-in key (`WATCH_KEY`), or one it made
itself:

- `POST /admin/enroll?minutes=10` (admin key) opens a window, 60 minutes at
  most. Answer: `{"ok":1,"until":<unix seconds>}`.
- `POST /v1/enroll` with `{"id":"<12 hex digits>","key":"<32 to 95 of A-Z a-z 0-9 _ ->"}`
  and no key header. `200 {"ok":1}` while the window is open, and the window
  closes with it; `403` when it is not open; `400` for anything malformed
  (which does not use the window up). The server stores the key's SHA-256
  under the id. From then on that key is accepted in `X-Watch-Key`.
- `DELETE /admin/enroll?id=<id>` (admin key) closes the window and forgets
  that watch's key.
- `/admin/state` lists `enrolled` (id and time) and `enroll_open`.
