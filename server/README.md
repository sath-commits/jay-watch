# The family server

The small server the watch talks to. It reads the Google Sheet, answers the
watch's hourly sync, carries voice messages between the watch and WhatsApp,
makes the daily words, hosts the watch firmware and emails a weekly summary.

The wire format is [`docs/protocol.md`](../docs/protocol.md). That file is the
contract; this README only covers running and operating the server.

- Python 3.12, FastAPI + uvicorn, SQLite (WAL) in `DATA_DIR`, httpx, Pillow, ffmpeg
- One process, one replica: the once-a-minute jobs and SQLite both assume it

## Run it locally

```sh
cd server
python3.12 -m venv .venv
.venv/bin/pip install -r requirements-dev.txt
sudo apt-get install -y ffmpeg libfribidi0 libharfbuzz0b libraqm0   # macOS: brew install ffmpeg fribidi

WATCH_KEY=local-watch ADMIN_KEY=local-admin DATA_DIR=/tmp/watch-data \
SHEET_FIXTURE=tests/fixtures/sheet_full.json PORT=8000 .venv/bin/python -m app
```

```sh
curl -s localhost:8000/healthz
curl -s -X POST localhost:8000/v1/sync -H 'X-Watch-Key: local-watch' \
  -d '{"v":1,"dev":"watch-206","fw":"1.0.0","t":0,"cfg":"","words":"","msg":0,"bat":[3920,71,0],"seq":0,"ev":[]}'
curl -s localhost:8000/admin/state -H 'X-Admin-Key: local-admin'
```

`SHEET_FIXTURE` makes the server read the Sheet from a JSON file
(`{"Activities": [[header...], [row...]], "Rewards": ...}`) instead of Google.
Two fixtures ship: `data/sheet_default.json` (the starting rows, also the
built-in fallback) and `tests/fixtures/sheet_full.json` (every column in use).

Check a Sheet export offline, with no server and no network:

```sh
.venv/bin/python -m app.sheet --check data/sheet_default.json
```

It prints the config the watch would get, or the rows and reasons that reject
it (exit code 1).

## Tests

```sh
cd server
.venv/bin/python -m pytest          # offline; all outbound HTTP is mocked
.venv/bin/mypy app scripts --ignore-missing-imports --strict
```

Tests that run real ffmpeg skip themselves when ffmpeg is not installed. The
raqm test fails (on purpose) when Pillow has no complex text shaping.

## Deploy on Railway

1. New service from this repo. Set the service's **Root Directory** to `server`
   so Railway finds `railway.json` and the `Dockerfile` (Dockerfile builder,
   health check `/healthz`).
2. Add a **volume** mounted at `/data`. The image sets `DATA_DIR=/data`. The
   database, firmware, voice messages and word pictures live there.
3. Keep it at **one replica**.
4. Set the variables below. Railway provides `PORT`.
5. Generate a domain. The watch's server URL is `https://<domain>`, and the
   WhatsApp webhook is `https://<domain>/wa/webhook`.

The image is `python:3.12-slim` plus `ffmpeg` and `libfribidi0`,
`libharfbuzz0b`, `libraqm0`. The build fails if Pillow cannot shape Tamil
(`PIL.features.check("raqm")`) or ffmpeg lacks the two encoders.

## Environment

Nothing secret is in the repo. Every integration switches itself off when its
variables are missing: the watch still syncs, and emails and WhatsApp messages
are stored in the database and logged as "not configured".

| Variable | Needed for | Default | Meaning |
|---|---|---|---|
| `WATCH_KEY` | the watch | none | Checked against `X-Watch-Key` on every `/v1/*` request. Unset: all refused |
| `ADMIN_KEY` | CI, admin | none | Checked against `X-Admin-Key` on `/admin/*` and firmware upload. Unset: all refused |
| `DATA_DIR` | storage | `./data` | Where SQLite and files live. `/data` on Railway (the volume) |
| `PORT` | listening | `8000` | Set by Railway |
| `SHEET_ID` | Sheet | none | The id in the Sheet's URL, between `/d/` and `/edit` |
| `GOOGLE_SERVICE_ACCOUNT_JSON` | Sheet | none | The service account's JSON key, the whole file as one string |
| `SHEET_FIXTURE` | local runs | none | Path of a JSON file to read instead of Google. Wins over `SHEET_ID` |
| `TZ_NAME` | time | `America/Los_Angeles` | Fallback time zone. The Sheet's "Time zone" setting overrides it |
| `CALENDAR_ICS_URL` | calendar | none | A Google Calendar's "secret address in iCal format". A secret: anyone holding it can read that calendar. See "The family calendar" |
| `CHILD_NAME` | messages | `your child` | What emails and WhatsApp messages call the child |
| `PARENT1_NAME`, `PARENT2_NAME` | messages | `Dad`, `Mom` | What they call the parents |
| `TAMIL_WORDS` | word of the day | off | `1` adds a Tamil word to the English one. It is also the example to copy for another language |
| `RESEND_API_KEY` | email | none | Resend API key |
| `EMAIL_TO` | email | none | Where problem reports and the weekly summary go. Commas for several |
| `EMAIL_PARENT1_VOICE` | email | none | One more address for her voice messages to Dad, and only those (an assistant that plays them) |
| `EMAIL_PARENT2` | email | none | Mom's address: her voice messages to Mom go only there, alerts to both. Without it all go to `EMAIL_TO`. Needs an `EMAIL_FROM` on a verified domain |
| `EMAIL_FROM` | email | `Family watch <onboarding@resend.dev>` | The sender. `onboarding@resend.dev` only delivers to the Resend account's own address |
| `WA_TOKEN` | WhatsApp | none | Cloud API access token (a system user token, so it does not expire) |
| `WA_PHONE_ID` | WhatsApp | none | The watch number's **phone number id** (not the number itself) |
| `WA_BUSINESS_ID` | WhatsApp | none | The WhatsApp Business Account id. Only needed when the log says `not linked` |
| `WA_VERIFY_TOKEN` | WhatsApp webhook | none | Any string you make up; typed into Meta's webhook form |
| `WA_APP_SECRET` | WhatsApp webhook | none | The Meta app's secret; signs every webhook delivery |
| `WA_TEMPLATE` | WhatsApp | `watch_message_waiting` | Name of the approved template |
| `WA_TEMPLATE_LANG` | WhatsApp | `en_US` | Its language code |
| `PARENT1_PHONE` | WhatsApp | none | Dad's number as E.164 digits, e.g. `14155550101` |
| `PARENT2_PHONE` | WhatsApp | none | Mom's number, same form |

Logs never hold keys, tokens or message audio. Phone numbers appear with all
but the last 2 digits masked. The access log has the method and path only, no
query string (uvicorn's own access log is off for that reason).

## The Google Sheet

### Sharing it with the server

Two ways. The server uses the first one whose variables are set.

**A. With a service account (the Sheet stays private).**

1. In Google Cloud: create a project, enable the **Google Sheets API**, create
   a **service account**, and make a **JSON key** for it.
2. Put the whole JSON file into `GOOGLE_SERVICE_ACCOUNT_JSON`.
3. In the Sheet: Share, paste the service account's email (`client_email` in
   the JSON, it ends in `iam.gserviceaccount.com`), role **Viewer**.
4. Set `SHEET_ID`.

**B. By link (no Google Cloud setup).**

1. In the Sheet: Share > General access > **Anyone with the link**, Viewer.
2. Set `SHEET_ID` and leave `GOOGLE_SERVICE_ACCOUNT_JSON` unset.

Anyone who has the link can then read the Sheet, though not change it. The
server reads each tab as a CSV export by the tab's id (`gid` in the Sheet's
URL). `SHEET_GIDS` lists the ids in the order Activities, Rewards,
Timetable, Countdowns, Settings, Bonus, Eggs (the last two may be left out), and defaults to `0,1,2,3,4,5,6`, which is
right only for a Sheet whose tabs have those ids. Look yours up in the address bar.

With a service account the server reads all the tabs with one
`values.batchGet` call (`FORMATTED_VALUE`). Either way it reads at every sync,
at most once per 60 seconds.

### Tabs (names and row 1 exactly as here)

| Tab | Columns |
|---|---|
| Activities | Name, Group (Must do, Practice, Track only), Kind (Timer, Tick), Minutes, Days, Remind at, Weekly target |
| Rewards | Ticket, Peanuts, Allowed days (Any, Weekend), Max per week |
| Timetable | Day (Monday..Sunday), Start, Name |
| Countdowns | Name, Date |
| Settings | Setting, Value |
| Bonus (optional) | Date, Peanuts (0 to 50), What for |
| Eggs (optional) | Treat |

**Bonus** gives her peanuts by hand. Add a row; the watch collects it at its
next sync (within the hour, or at once with Settings > Sync now) and a card
tells her what it was for, up to 40 letters. A row counts once all three cells
are filled and its date has come; `12/25` is enough for the date. Each day's
total is compared with what that day was already given, so fixing a typo gives
nothing twice, and raising a number gives the difference. Nothing is ever taken
back, so do not reuse a row on the same day: add a new one. Rows over 7 days
old are ignored. A bad row is emailed and never holds up the other tabs.
With 0 peanuts the row is a free treat (`30 more minutes with friends`): she
gets the card and pays nothing. The same words count once a day.
`30 more minutes of games` (or `of Snake`) really adds the time, for that day,
to Snake and the maze; it needs watch version 0.1.19.

**Eggs** lists real treats, up to 12, one a row (`Chocolate`, `20 min
YouTube`). Each weekly egg holds the next one in the list, on top of the hat,
colour or trick, and both parents get a WhatsApp message saying what she won. With no list
an egg holds only the hat, colour or trick.

A Rewards or Eggs row gives extra game time when its name says so: `10 more minutes of
games` (or `of Snake`). Snake and the maze share it.

Settings, by exact name: School quiet start, School quiet end, School days,
Bedtime quiet start, Bedtime quiet end, Wake-up alarm, Bedtime alarm, Must-do
deadline, Rest days per week (0 to 7, default 1), Default brightness (Low,
Mid, High; default Mid), Screen timeout seconds (3 to 60, default 5), Snake
minutes per day (0 to 120, default 10; Snake and the tilt maze share them), Math level (Auto, Level 1 to Level 5;
default Auto), Muse chat (Main or Side, default Main: Side keeps what she says to
Muse, and Muse's answers, in a chat of the watch's own), Time zone (an IANA name such as `America/Los_Angeles`).

- Bedtime quiet start and end are the watch's night: vibration only, no syncs, dimmest screen,
  and sleep is logged. The alarms are separate and may stay blank.
- Times: `17:00`, `5:00 PM`, `5pm`. Blank means none or off. A bare `5` is
  refused, because it could mean either end of the day.
- Days: `Every day`, `Weekdays`, `Weekend`, or lists and ranges such as
  `Mon, Wed, Fri` and `Mon-Fri`. Blank means every day.
- Dates: `2027-05-01`, `5/1/2027`, `May 1, 2027`.
- Names: at most 28 characters. Activity names and ticket names must be unique.
- Other ranges: Minutes 1 to 600 for a Timer, Peanuts 0 to 9999, Max per week
  0 to 99, Weekly target 0 to 7.

### What happens on a bad Sheet

- A row the watch cannot use (unknown choice, a Timer without Minutes, a bad
  time, a name too long, a duplicate, an unknown setting ...) rejects the whole
  new version. The watch keeps the **last good version**, which is stored in
  SQLite and survives restarts. You get an email with each row and its reason.
- Rows over the watch's limits (24 activities, 12 tickets, 60 timetable rows,
  8 countdowns) and weekly targets beyond the first 3 are **left out and
  reported** in the same email, and the version is accepted.
- One email per distinct set of problems: an unfixed Sheet does not email at
  every sync. A changed set emails again. A clean Sheet after a problem sends a
  short "all clear".
- If there has never been a good version, the watch gets the built-in starting
  rows (`data/sheet_default.json`).
- `POST /admin/sheet/check` forces a read and returns the problems.

## The family calendar

Optional. With `CALENDAR_ICS_URL` set, the server reads that calendar at most
every 15 minutes, works out the timed events of the next seven days (repeats
included) and adds them to the watch's timetable next to the Sheet's rows. On
the watch they show on the School screen and as the next class on the
pull-down. Nothing changes on the watch for this.

Use a calendar that holds only what she should see, for example one called
"Watch" with the classes. Every timed event in it lands on her wrist.

Where the address is: Google Calendar on a computer, Settings, pick the
calendar on the left, "Integrate calendar", "Secret address in iCal format".
Put it in the Railway variable, not in git and not in a chat.

Left out: all-day events, cancelled events, anything past the first 40 in the
week, and characters the watch's font cannot draw. Names are cut to 28
characters. If the calendar cannot be read, the last good copy is used; if
there is none, the Sheet's timetable is served alone. `/admin/state` shows
`calendar`: on or off, how many events this week, and the last error.

A watch that has not synced for more than seven days shows last week's rows
on the same weekdays until it syncs again.

## WhatsApp: the facts the code depends on

Set these up in Meta's developer console (WhatsApp > API Setup and
Configuration). The code was written against the Cloud API docs and tested
with the HTTP layer mocked.

- **API**: WhatsApp Cloud API on `graph.facebook.com`, version `v24.0`
  (`GRAPH_VERSION` in `app/whatsapp.py`, and again in
  `scripts/create_wa_template.py`).
- **Webhook**: callback URL `https://<domain>/wa/webhook`, verify token
  `WA_VERIFY_TOKEN`, subscribed to the `messages` field. Every delivery must
  carry `X-Hub-Signature-256` made with the app secret (`WA_APP_SECRET`), or it
  gets 403.
- **Link**: at each start the server subscribes the account that holds
  `WA_PHONE_ID` to the app (`link_account`); the log says `linked` or why not.
  Meta sends real messages only to a published app. `/privacy` is the page it
  asks for, and `/privacy#delete` the data deletion link.
- **Token**: `WA_TOKEN` needs `whatsapp_business_messaging`. The template
  script also needs `whatsapp_business_management`.
- **Senders**: only `PARENT1_PHONE` and `PARENT2_PHONE` are accepted. The webhook's
  `from` is compared as digits. Anything else is ignored and logged masked.
- **Inbound voice note**: the media is fetched in two steps (media id to URL,
  then the bytes, both with the bearer token), converted to 16 kHz mono IMA
  ADPCM WAV, cut at 60 seconds, and becomes the watch's next message id. The
  parent gets "Sent to your child's watch. It arrives at the next sync."
- **Inbound text** (or a picture, a sticker ...): answered with a note that the
  watch plays voice notes only. It still re-opens the 24 hour window.
- **Outbound voice**: the watch's WAV becomes Ogg/Opus (mono, 24 kbit/s), is
  uploaded as `audio/ogg` media and sent as an audio message with
  `"voice": true` so it shows as a voice note. If the API refuses that flag
  (error 100), it is sent again as plain audio.
- **24 hour rule**: every outbound message goes through the `outbox` table.
  It is sent directly only if that parent wrote within the last 23 h 55 min.
  Otherwise it waits, and the parent gets the template, at most once per 6
  hours per parent. Their reply sends the queue in order. Error 131047 from
  Meta (on the send, or later in a status webhook) is handled the same way.
  A text that waited over an hour says since when.
- **Template**: name `watch_message_waiting`, language `en_US`, category
  Utility, no variables, body exactly:

  > Your child's watch has a message for you. Reply to this chat to receive it.

  Create and submit it, and see its status:

  ```sh
  WABA_ID=<WhatsApp Business Account id> WA_TOKEN=<token> .venv/bin/python scripts/create_wa_template.py
  .venv/bin/python scripts/create_wa_template.py --waba-id <id> --token <token> --status
  ```

  Watch the **category** the script prints. If Meta files the template under
  Marketing instead of Utility, change the wording and submit again: Meta does
  not deliver marketing templates to US numbers.

## Firmware

CI uploads a build with the admin key:

```sh
curl -fsS -X POST "https://<domain>/v1/fw/watch-206?ver=1.0.4" \
  -H "X-Admin-Key: $ADMIN_KEY" --data-binary @build/jay-watch.bin
```

The server reads `esp_app_desc_t` from the image (magic `0xABCD5432` at file
offset 32). It refuses the upload unless the project name is `jay-watch`,
the embedded version equals `ver`, and `ver` is newer (numeric, dotted) than
the newest stored build. Answers: `200 {"ok":1,"ver":...,"n":...,"sha":...}`,
`400` or `409` (not newer) with `{"ok":0,"err":"..."}`. The newest 3 builds are
kept.

## Admin

| Call | What it does |
|---|---|
| `GET /healthz` | `{"ok":1}`, no key |
| `GET /admin/state` | Last sync, battery, config revision and its source, pending outbox and email counts, the last Sheet problems, which integrations are on |
| `GET /admin/events?kind=bat,rpl&hours=24&limit=500` | The watch's own log, oldest first, as `[time, kind, a, b, c]`: the battery curve (`bat`), the replayed day's marks (`rpl`), system events (`sys`). `kind` is optional |
| `POST /admin/sheet/check` | Reads the Sheet now, returns the problems, emails them if they are new |
| `POST /admin/summary?send=0\|1&week=YYYY-MM-DD` | The weekly summary as JSON and HTML. `send=1` also emails it. `week` is any day of the week wanted (default: this week) |

## Scheduled jobs (once a minute, in the server process)

- **Deadline fallback**: if the must-do deadline passed 10 minutes ago, the
  watch has not synced since the deadline, and no `dl` event or all-done state
  is known for today, both parents get one message: "The watch hasn't checked
  in since 3:42 PM. Still open then: ...".
- **Weekly summary**: Sundays from 18:00 local time, once per week.
- Email instead: what WhatsApp refused, or has not taken for 10 minutes (30 s
  when the parent has not written for 24 h, so it cannot), goes
  to `EMAIL_TO` (alerts together, each voice message as an MP3), when email is on
- Retries for queued WhatsApp messages and emails, and deletion of old audio
  (her sent messages after 7 days; the parents' voice notes 30 days after the
  watch has them).

## Files

| Path | What |
|---|---|
| `app/main.py` | Routes, auth, wiring |
| `app/sync.py` | `POST /v1/sync` |
| `app/events.py` | Event storage (idempotent), what a day's events mean |
| `app/sheet.py`, `app/parse.py`, `app/google.py` | The Sheet: validation, cell parsing, the Google read |
| `app/whatsapp.py`, `app/notify.py`, `app/audio.py` | WhatsApp, what the parents are told, ffmpeg |
| `app/words.py` | Daily words and Tamil word pictures |
| `app/firmware.py` | Firmware checks and storage |
| `app/summary.py`, `app/scheduler.py` | Weekly summary, once-a-minute jobs |
| `app/mailer.py`, `app/db.py`, `app/config.py`, `app/util.py`, `app/context.py` | Email, SQLite, settings, helpers |
| `data/words_ta.json`, `data/words_en.json`, `data/WORDS_REVIEW.md` | Word lists and the review note |
| `fonts/NotoSansTamil-Bold.ttf`, `fonts/OFL.txt` | The Tamil font (SIL Open Font License) |
| `scripts/create_wa_template.py` | Creates the WhatsApp template |

## Giving a watch its key

Instead of copying `WATCH_KEY` onto a watch, let the watch register its own:
open a window with `POST /admin/enroll` (admin key), then run
`esp32/tools/watch/setup.py <port> enroll <this server> <watch id>` on the
computer the watch is plugged into. Details in `docs/protocol.md`.
