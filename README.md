# Jay Watch

A small touchscreen watch for kids that you build and control yourself. It runs on an off-the-shelf
board. You decide what is on it by editing a Google Sheet.

<p>
<img src="docs/screens/clock.png" width="180" alt="Clock face with Jay the blue jay, the next reminder, steps and peanuts">
<img src="docs/screens/today-peanut.png" width="180" alt="Today's list: must-dos ticked, each with a peanut">
<img src="docs/screens/tickets.png" width="180" alt="Prizes that cost peanuts">
<img src="docs/screens/messages.png" width="180" alt="Voice messages to and from two parents">
</p>

## What it does

- **A daily list.** Must-dos first, such as homework and putting toys away. Then practice and extra chores. Finishing
  one earns a peanut.
- **Jay, a blue jay.** Peanuts feed him, or buy prizes you choose: a movie pick, ice cream, a trip to the
  playground. Prizes stay closed until the must-dos are done.
- **Voice messages.** The child holds a picture to record. It reaches the parent by email, or WhatsApp if you set it up.
- **Timers, reminders, alarms, a school timetable and countdowns.**
- **Games with a daily limit:** Snake and a tilt maze. The code is open, so you can build others if you know some C.
- **Math and a word of the day,** with no limit.
- **Steps and sleep,** as today's numbers only.

Left out on purpose: a browser, an app store, scores, leaderboards and streaks.

[See every screen.](docs/screens)

## Before you start

This is a hobby project from one family, not a product. Please read this part.

- **It takes an afternoon and a terminal.** You will flash a board over USB and run a small server.
- **It is not a safety device.** No GPS, no calling, no emergency button. Messages can be up to an hour late.
- **Battery is about a day.** In our one full day of logging, a watch went from 100% to 23% in 24 hours.
- **It is a development board with a lithium battery.** It is not certified as a toy, and it is not waterproof as far as
  we know. Read [Safety and responsibility](#safety-and-responsibility) first.
- **You hold your child's data.** Their recordings, steps and sleep sit on the server you run. Keep its keys private.

## What you need

| Thing | Notes |
|---|---|
| Waveshare ESP32-S3-Touch-AMOLED-2.06 | The S3 version. The C6 version looks the same and will not work |
| A computer with a USB-C data cable | Mac or Linux |
| A place to run the server | Written for [Railway](https://railway.com). Anything that runs a Docker container over HTTPS will do |
| A Google account | For the Sheet |
| A [Resend](https://resend.com) account | Sends the emails |
| WhatsApp Cloud API | Optional and fiddly. Needed only to send voice notes **to** the watch |

**[Set it up: docs/setup.md](docs/setup.md)**

## Why it is built on the Muse SDK

Meta's open source [Muse Gadget SDK](https://github.com/facebookincubator/muse-gadget-sdk) already runs on this exact
board. It handles the screen, touch, sound, buttons, charging, Wi-Fi and safe updates, so this project could start with
the watch itself.

The SDK's main purpose is talking to Muse, Meta's AI assistant. **That is off here, and it is not for your child.**
[Muse's terms](https://muse.ai/terms) say you cannot use it if you are under 18. With it off, the watch does not pair
with Muse, keeps Bluetooth off, and needs no Muse account or SDK token. If you turn it on, those terms and the
[SDK token terms](https://gadgets.muse.ai/sdk-terms) apply to you.

## Safety and responsibility

This is free source code, shared so other parents can learn from it. It is not a product or a service. If you build it,
**you do so at your own risk, and you are responsible for the watch you make and for the child who wears it.**

- **No warranty.** The code and instructions come "as is", with no promise that they are safe, correct or fit for a
  child. To the extent the law allows, the authors and contributors are not liable for injury, damage, lost data or any
  other loss from building or using it. Sections 7 and 8 of the [license](LICENSE) say this in full.
- **Battery.** A lithium battery can overheat, burn or catch fire. Use the right one, do not use a damaged or swollen
  one, and have an adult charge it, off the wrist and not in bed.
- **Fit for a child.** Nobody has tested or certified this as a toy, a wearable or a children's product. Check for
  small parts, sharp edges, heat and skin irritation, and supervise your child.
- **Not for emergencies or health.** Do not rely on it to reach or find your child, or for medical information. Its
  reminders, messages, steps and sleep can be late, wrong or missing.
- **Privacy.** You run the server and hold the data. Keeping it secure is up to you, and so is following the law where
  you live, including on recording voices.
- **Giving or selling one to someone else** can bring product safety and children's privacy rules with it. Those are
  yours to check.

Nothing here is legal or safety advice.

## Where things are

| Folder | What |
|---|---|
| `esp32/components/watch` | The watch: rules, screens, hardware layer, tests and a desktop simulator |
| `server` | The family server ([README](server/README.md)) |
| `docs` | [Setup](docs/setup.md), [how the firmware fits together](docs/plat-notes.md), [the protocol](docs/protocol.md), [battery](docs/battery.md) |
| `esp32` (the rest), `protocols` | The Muse Gadget SDK, with small changes. Its own docs describe many boards and mention folders that are not in this repo |

Tests, no hardware needed:

```sh
esp32/components/watch/tests/run.sh
cd server && pip install -r requirements-dev.txt && python -m pytest
```

## License and credits

[Apache 2.0](LICENSE). Built on the [Muse Gadget SDK](https://github.com/facebookincubator/muse-gadget-sdk),
Copyright (c) Meta Platforms, Inc. and affiliates. Some bundled components carry their own licenses, kept next to them.
[NOTICE.md](NOTICE.md) lists what was changed. Not made by, affiliated with or endorsed by Meta or Waveshare.
