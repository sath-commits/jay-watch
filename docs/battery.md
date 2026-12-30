# Battery

What we know, from one watch. There was no current meter, so these come from the battery percentage and are rough.

| When | Result |
|---|---|
| Early build, left alone with the screen dark | 98% to 1% in 29.5 hours |
| After Wi-Fi was limited to when it is needed | 4.7% an hour |
| After the Wi-Fi radio was stopped between uses | 3.2% an hour over a full day |

These were different days with different use, so do not read them as exact savings. Since the last row, the network timers
also stop with the radio and the processor powers down in light sleep. The effect of that is not measured.

What saves power:

- Wi-Fi is on only for a sync, a message or an update.
- Black backgrounds: a black pixel on this panel is off.
- Only what changed is redrawn. On the clock, Jay only blinks.
- The clock dims after 4 seconds and the screen goes off by itself.
- The motion chip stores samples while the main chip sleeps.
- No syncs in the bedtime quiet hours.

Things to know if you want to go further:

- Do not switch off ALDO1, the audio supply. The microphone chip then holds the shared I2C bus.
- Switching off the display supply (ALDO2) in the dark is written (`WATCH_PANEL_POWER_OFF`) but has never been tried.
  So is deep sleep (`WATCH_DEEP_SLEEP`).
- Owners report about 2 mA as the floor in deep sleep:
  https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06/issues/6
- The server's log has a `power:` line at each sync that shows how long the chip slept and what woke it.
- A multimeter in series with the battery would settle in a minute what the percentage takes a night to show.
