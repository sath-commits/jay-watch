# The watch on the real board: platform notes

This is the companion to `esp32/components/watch/plat/`: the layer that runs
the portable watch (`core/`, `ui/`, `fonts/`) on the Waveshare
ESP32-S3-Touch-AMOLED-2.06 inside the Muse gadget SDK.

**Status.** The watch this comes from has been worn daily. This public copy, with Muse off, has been
built and its host tests pass, but it has not been run on a board. Notes below that say something was
never tried may be older than that.

Setting one up from scratch: [setup.md](setup.md).

## Build and flash

```
cd esp32
. ~/.espressif/esp-idf-v6.0.3/export.sh
tools/muse/board.sh build watch-206          # -> build-watch-206/jay-watch.bin
tools/muse/board.sh flash watch-206 [port]
MUSE_LOCAL_TTS=1 tools/muse/board.sh build watch-206   # Muse speaks its replies
```

- `watch-206` is the stock `s3-206` profile plus `devices/sdkconfig.watch-206`
  and `-DWATCH_APP=1`. The second makes the project `jay-watch` with the
  version in `esp32/watch_version.txt` (a plain dotted number, `0.1.0`): the
  server offers an update only to that name and that kind of version.
- The stock build (`tools/muse/board.sh build s3-206`) is unchanged and still
  produces `muse-gadget.bin`.
- Flashing over the stock firmware keeps NVS: the watch stays paired, keeps
  its Wi-Fi and its SDK token. Put the token in as for any SDK build; the
  build prints a warning without one.
- The image is signed with `esp32/dev_signing_key.pem` (the SDK's setting). A
  firmware offered over the air must be signed with the same key or
  `esp_ota_end()` refuses it.

### Muse speaking (`MUSE_LOCAL_TTS=1`)

Muse's replies are text; the SDK speaks them when `CONFIG_MUSE_LOCAL_TTS` is
on (`devices/sdkconfig.local-tts`, untracked: the TTS server's URL and key).
`board.sh` adds that file for `watch-206` exactly as for any board, before
the watch's own profile. The speech is the SDK's (`muse_chat_session.cpp`
fetches MP3 for each sentence and plays it through its decoder); the watch
only has to stay out of the way:

- the watch's own sounds stop and do not start while a Muse turn is under way;
- the screen timeout is held off while Muse listens, thinks or speaks, so the
  reply's text stays up while it is spoken (`ui_service` in `w_plat.c`);
- the Muse screen shows the caption from `muse_state_caption()` either way.

Without that file the build is the same with text only. Only voice turns are
spoken, and the SDK's speaker switch (off) silences them. The SDK's "install
firmware from the TTS server" option (`MUSE_OTA_PULL`) needs
`HOMEHUB_VOICE`, which the Muse profile does not set, so the smart speaker's
firmware cannot arrive on the watch that way.

## Setting up one watch (console)

The console is the chip's USB port (any serial terminal). Lines that
start with `>` are commands; the SDK wipes them from its buffer after use.

| Line | What it does | Answer |
| --- | --- | --- |
| `>watch_key=<key>` | Stores the server key (`X-Watch-Key`) in NVS. 8 to 95 printable characters. | `@watch_key ok` (the log says only its length) |
| `>watch_url=https://...` | Stores a server address that replaces the built-in one on this watch. `https` only. | `@watch_url ok` |
| `>watch` | Status, one JSON line: firmware, uptime, free internal RAM, largest block, lowest ever, free PSRAM, screen, sync state, battery, and whether the server, files, RTC and motion chip are there. | `@watch {...}` |
| `>watch_sync` | Sync now. | |
| `>watch_buzz=<0-4>` | Play a vibration pattern (tap, done, remind, alarm, message). | |
| `>watch_sound=<1-4>` | Play a tune (remind, alarm, done, treasure). | |
| `>watch_awake=1` / `=0` | Keep the chip awake (no light sleep, full clock) so this console survives a dark screen. Kept in NVS. Send `0` before measuring the battery or handing the watch over. | `@watch_awake on` |
| `>watch_ota_fail=1` | The next new firmware fails its trial on purpose, once, so the rollback can be seen. `0` takes it back. | `@watch_ota_fail armed` |
| `>watch_perf` | Frames drawn since the last ask, their render cost, how long the last fake press took to show (`answer_ms`), and animation runs (frames under 100 ms apart): count, length, frames a second times 10, longest gap. | `@watch_perf {...}` |
| `>watch_replay=night` | The modelled day, run by the watch itself once the cable is pulled (`plat/w_replay.c`): about 100 minutes of screens, Snake, Muse, syncs, cards and voice, then sleep until the cable is back. `quick` is a ten-minute pass, `off` stops it, seven numbers set each row. Its battery marks reach the server as `rpl` events; `tools/watch/replay_report.py` prints the table. | `@watch_replay armed: pull the cable` |
| `>watch_ota` | Ask the server for an update at the next sync, which starts now, instead of once a day. | `@watch_ota ok` |
| `>watch_tts=https://...`, `>watch_tts_key=<key>` | Muse's voice: the TTS server's address and key, kept in NVS. They win over the build's. Used from the next start. | `@watch_tts ok` |
| `p` | A screenshot, in the SDK's format: `tools/muse/snap.py <port> "" out.png`. | |
| `>watch_btn=boot` / `pwr` / `both[,ms]` | Press a button for `ms` (default 80; `both,3200` opens parent settings). | `@watch_btn ok` |
| `>watch_tap=x,y`, `>watch_swipe=x1,y1,x2,y2[,ms]` | A tap or a swipe, as a finger would. | |
| `>watch_bri=<1-100>` | Panel brightness in percent until the screen next comes on, for picking levels by eye. | `@watch_bri ok` |
| `>watch_open=<screen>[,arg]`, `>watch_home`, `>watch_wake` | Open a screen by name (`today`, `snake`, `maze`, `settings`, `torch`, ...; `messages,1` is the pull-down), back to the clock, screen on. | |

The last four rows are the developer tools (`CONFIG_WATCH_DEV_TOOLS`,
`plat/w_dev.c`): they let every screen be driven and photographed over the
cable with nobody at the watch.

### The key, without typing it

`esp32/tools/watch/setup.py <port> enroll <server> <watch id>` makes a random
key on the computer the watch is plugged into, registers it with the server
(`POST /v1/enroll`, accepted once, only while a parent holds the window open
with `POST /admin/enroll`) and stores it on the watch. The server keeps only
the key's SHA-256. Nobody sees the key and it is in no log.
`setup.py <port> tts <sdkconfig file>` copies the TTS address and key the
same way.

The key is never in git, in the build or in a log. The address is built in
(`CONFIG_WATCH_SERVER_URL` in `devices/sdkconfig.watch-206`); it is not a
secret. Wi-Fi is set up on the watch: Settings > Wi-Fi.

## How the pieces fit

With `CONFIG_WATCH_APP` the SDK's own screen (`muse_ui.c`, the menu, the
faces) is not compiled. `plat/w_plat.c` provides `muse_ui_start()` and the
few other `muse_ui_*` functions the SDK calls, so `muse_app_run()` starts the
watch where it would have started the Muse face. Everything else in the SDK
runs as before: pairing, Wi-Fi, the voice task, Muse's chat session.

| File | Job |
| --- | --- |
| `w_plat.c` | Start-up, the `w_port_t` table the UI calls, the UI's 20 ms service timer, the platform task. |
| `w_buttons.c` | BOOT and PWR edges from the board file to `w_ui_key()`. |
| `w_screen.c` | Screen on/off and three brightness levels; drives the SDK's "asleep" flag. |
| `w_power.c` | What may sleep; AXP2101 rail switch; deep sleep (off by default). |
| `w_pair.c` | Pairing prompts drawn over the UI; opens phone setup from parent settings. |
| `w_buzz.c` | Vibration patterns on GPIO18, pulses 300 ms at most, ALDO3 on only around them. |
| `w_sound.c` | Four tunes and voice-message playback through the SDK's speaker path. |
| `w_clock.c` | PCF85063 RTC, the time zone offset kept in NVS. |
| `w_motion.c` | QMI8658 samples from its FIFO, counted in `core/w_pedo.c` (steps, active minutes), and night stillness (sleep log). |
| `w_store.c` | NVS and the LittleFS partition; saves and restores the model. |
| `w_net.c` | HTTPS to the family server, the sync, when the radio is used. |
| `w_vm.c` | Voice messages (record, upload, fetch, list, play) and Tamil word pictures. |
| `w_adpcm.c` | IMA ADPCM WAV codec, plain C, tested on the host (`tests/test_adpcm.c`). |
| `w_ota.c` | Firmware updates from the family server and the first-boot self-test. |
| `w_battery.c` | Battery for the UI and the `bat` event every 10 minutes. |
| `w_console.c` | The `>watch...` console lines. |
| `w_lv_assert.h` | Included ahead of every watch source: repairs the SDK's LVGL assert handler, which reaches this component with its semicolon lost. |

### Tasks and the one lock

`core/` and `ui/` are single-threaded. The display lock
(`muse_board->display_lock`) is also the model's lock: `w_plat_lock()` /
`w_plat_unlock()`. Anything that touches the model or LVGL from outside the
LVGL task takes it. Network, audio and file work never happen on the LVGL
task and never while holding the lock for long.

| Task | Stack | Lives | Does |
| --- | --- | --- | --- |
| LVGL (the SDK's) | SDK | always | the UI, `ui_service` every 20 ms |
| `w_plat` | 4 KB | always | once a second awake, up to a minute dark: ticks the model while dark, motion, battery, saving, starts the others |
| net | 9 KB | only during a sync, an upload or a download | all HTTPS |
| audio | 4 KB | only while a sound plays | tunes and voice messages |

Big buffers (recording, a WAV being played, sync JSON, word pictures) are in
PSRAM. `w_cfg_t` (3.7 KB) is never put on a stack.

### Buttons and Muse's talk

The board file debounces BOOT (GPIO0) and PWR (GPIO10) and, under
`CONFIG_WATCH_APP`, hands every edge to `muse_watch_button()` instead of the
SDK's input task. The two-button rules live in `ui/`. When they decide a hold
of BOOT is Muse's talk, `w_port_t.talk` calls the SDK's
`muse_input_touch_talk()`, the same entry the stock touch-to-talk uses. One
press bypasses the UI: BOOT confirms a pairing while the Muse app waits.

### Sounds and the microphone

The SDK's voice task is the only reader of the microphone. A voice message
is recorded from a tap in that task (`muse_watch_mic()` in `muse_audio.c`),
encoded to ADPCM a block at a time into PSRAM. Sounds go out through
`muse_audio_write_aux()`. Muse has the speaker first.

### Storage

- NVS namespace `watch`: `key`, `url`, `clk` (time zone), OTA bookkeeping
  (`ota_offer`, `ota_day`, `ota_bad`), and `state` only as a fallback.
- LittleFS on the `files` partition (4 MB), mounted at `/w`: `state.bin`, the
  event log (`log.bin`), `cfg.json`, `words.json`, `/w/vm` (up to 8 arrived messages and
  their index), `/w/out` (messages waiting to be sent), `/w/pic` (word
  pictures). Files are written to a temporary name and renamed.
- State is saved when it changed, at most every 20 s; the log at most every
  60 s; both before a restart or deep sleep. Kept out of NVS so its 48 KB is
  not worn.
- The `files` partition is the watch's: `WATCH_APP` cannot be combined with
  the SDK's WASM apps.

### Network and sync

A sync is one HTTPS session (IDF certificate bundle): send the events,
receive the config, then fetch what it named (word pictures, voice messages),
send waiting voice messages, and install an update if one is due. Keys and
bodies are never logged.

When: 25 s after start, then every `CONFIG_WATCH_SYNC_MINUTES` when the model
allows (quiet hours), at once for an urgent event or when Messages is opened
(20 s apart), an hour after a failure. On battery
Wi-Fi is off unless `muse_watch_wants_wifi()` (`plat/w_net.c`) says otherwise:
a sync, Muse (from the press of BOOT until two minutes after a turn), phone
setup, or the first three minutes after a start. The SDK's input task asks it
and joins or leaves.

### Updates

1. The watch asks once a day, inside a sync (`ota` in the reply). On the
   charger it also asks once, 30 s after it is plugged in, day or night.
2. It downloads and installs only on the charger with the battery above 50%.
   The offer is remembered until then.
3. The file is `GET /v1/fw/watch-206/<ver>.bin` on the family server, never
   the Muse app's update (off: `CONFIG_HOMEHUB_OTA_ENABLED`) and never the
   smart speaker's file. Before a byte is written the image must name itself
   `jay-watch` with the offered version; then size, SHA-256 and the
   signature are checked.
4. First boot of a new image is a trial: screen started, touch chip
   answered, Wi-Fi joined and one sync done within
   `CONFIG_WATCH_OTA_SELFTEST_MINUTES`. Pass: kept (`sys` 2). Fail: rolled
   back (`sys` 3) and that version is not tried again for 7 days.

### BLE after pairing, and memory

Measured on the real watch with the stock firmware (unpaired, BLE
advertising): free internal RAM fell from 130 KB to 90 KB when BLE started
and to 36 KB at "ready". So:

- A **paired** watch does not start BLE at boot (`main/app.c`: the eager
  start is skipped under `CONFIG_WATCH_APP`). That keeps about 40 KB of
  internal RAM. Pairing is not broken: an unpaired watch starts BLE as
  before, and Parent settings > Wi-Fi (`w_pair_setup()`) turns phone setup
  on, which starts BLE then.
- Buffers are in PSRAM; the watch adds one permanent 4 KB task; the net and
  audio tasks exist only while they work.
- The log shows the numbers to hold against the 64 KB budget:
  `watch 0.1.0 up: free internal ..., largest block ...` at the end of
  start-up, `settled: free internal ..., largest block ..., lowest ...,
  psram ...` a little later, and `>watch` at any time.

## Every switch

`components/watch/Kconfig`, menu "Kids' watch". Set in
`devices/sdkconfig.watch-206` or `build-watch-206/sdkconfig`.

| Switch | Default | What it does |
| --- | --- | --- |
| `WATCH_APP` | n (y in the profile) | The watch instead of the Muse face. Only on this board, not with WASM apps. |
| `WATCH_CHILD_NAME` | "friend" | Name on the screens. |
| `WATCH_PARENT1_NAME`, `WATCH_PARENT2_NAME` | "Dad", "Mom" | The two people in Messages. |
| `WATCH_SERVER_URL` | "" | Server address; `>watch_url=` overrides it on one watch. |
| `WATCH_DEV_ALLOW_HTTP` | n | Developer: accept an `http://` server (a laptop on the desk). |
| `WATCH_TZ_OFFSET_MIN` | -480 | Local time offset until the first sync sets it. |
| `WATCH_FACES`, `WATCH_TIMETABLE`, `WATCH_COUNTDOWNS`, `WATCH_ACTIVE_MINUTES`, `WATCH_WORD_PICTURES`, `WATCH_MATH`, `WATCH_SNAKE`, `WATCH_NEST`, `WATCH_WORDS`, `WATCH_QUEST`, `WATCH_MESSAGES`, `WATCH_STEPS`, `WATCH_SLEEP_LOG` | y | One feature each; off removes its screen and its code. |
| `WATCH_MUSE` | n | Muse on a hold of BOOT. Off: no pairing and no Bluetooth. Its terms do not allow users under 18. To speak replies it also needs `CONFIG_MUSE_LOCAL_TTS`. |
| `WATCH_DEV_KEEP_USB` | y | Developer: stay awake (no light or deep sleep) while USB power is present and for three minutes after a start, so the console stays. Turn off for battery measurements and for the charger's own numbers. |
| `WATCH_DEV_TOOLS` | n | Developer: fake buttons, fake touches, screenshots and the scripted battery day on the console. Turn it on for a session at the desk. |
| `WATCH_DEEP_SLEEP` | n | Experimental: deep sleep after a while dark; BOOT, PWR or the next deadline wakes it (a restart). |
| `WATCH_DEEP_SLEEP_AFTER_S` | 180 | Seconds dark before that. |
| `WATCH_PANEL_POWER_OFF` | n | Experimental: cut the display rail (ALDO2) with the screen off. |
| `WATCH_SYNC_MINUTES` | 60 | Minutes between syncs. |
| `WATCH_OTA_SELFTEST_MINUTES` | 15 | Minutes a new firmware has to prove itself. |

`WATCH_DEPS` is internal (it lets the component manager fetch LittleFS only
for the watch build).

## What was changed in the SDK

- `components/muse/boards/board_waveshare_s3_206.c`: PWR on GPIO10; buttons
  to the watch under `CONFIG_WATCH_APP`; the I2C bus, touch check and panel
  power for the watch.
- `components/muse/muse_pmu.c`: switch and read an AXP2101 ALDO rail.
- `components/muse/muse_audio.c`, `muse_voice.c`, `muse_input.c`: the
  microphone tap, a second speaker entry, dropping a talk, a wake kick.
- `components/muse/muse_input.c`: Wi-Fi on battery follows the watch
  (`muse_watch_wants_wifi()`); 80 MHz while idle with the screen on.
- `components/muse/CMakeLists.txt`: leaves the stock screen out for the watch.
- `main/app.c`: the watch's own update check replaces the SDK's 300 s rule;
  BLE starts lazily. `main/muse_glue.c`: `>watch...` console lines.
- `CMakeLists.txt`, `cmake/validate_config.cmake`, `tools/muse/board.sh`,
  `tools/muse/ports.py`: the `watch-206` build.
