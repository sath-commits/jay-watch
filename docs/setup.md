# Setting up a watch

First read [Safety and responsibility](../README.md#safety-and-responsibility).

Allow an afternoon. Do it in this order: Sheet, server, watch.

You will make two passwords along the way. Keep both out of git and out of chats.

## 1. The Google Sheet

1. Upload [`sheet-template.xlsx`](sheet-template.xlsx) to Google Drive, open it, and choose File > Save as Google Sheets.
2. Change the rows to suit your child. Leave the tab names and the first row of each tab as they are.
3. Let the server read it. The private way is a Google service account
   ([server README](../server/README.md#sharing-it-with-the-server), option A). The quick way is Share > Anyone with the
   link > Viewer. With that, anyone who gets the link can read your child's schedule.
4. Note the Sheet's id: the part of its address between `/d/` and `/edit`.
5. Only for the quick way: click each tab and note the number after `gid=` in the address. You need them in this order:
   Activities, Rewards, Timetable, Countdowns, Settings, Bonus, Eggs.

## 2. The server

1. Put your own copy of this repository on GitHub. Make it **private**.
2. In Railway, make a service from it. Set its Root Directory to `server`.
3. Add a volume at `/data`, and generate a domain.
4. Set these variables:

   | Variable | Value |
   |---|---|
   | `ADMIN_KEY` | A long random password. `openssl rand -hex 32` makes one |
   | `SHEET_ID` | From step 1 |
   | `SHEET_GIDS` | Quick way only: the seven numbers, with commas between |
   | `TZ_NAME` | Your time zone, such as `America/New_York` |
   | `CHILD_NAME` | What emails call your child |
   | `PARENT1_NAME`, `PARENT2_NAME` | What the parents are called. Dad and Mom if left out |
   | `RESEND_API_KEY` | From Resend |
   | `EMAIL_TO` | Your email address |

   Without a domain of your own, Resend only delivers to the address you signed up with. A second parent
   (`EMAIL_PARENT2`) needs a verified domain and `EMAIL_FROM`.
5. Check it: `https://YOUR-SERVER/healthz` should show `{"ok":1}`.

## 3. The firmware

1. Install [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/) v6.0.3 for the ESP32-S3
   and activate it in your terminal.
2. Set the names shown on the watch by adding these lines to `esp32/devices/sdkconfig.watch-206`:

   ```
   CONFIG_WATCH_CHILD_NAME="..."
   CONFIG_WATCH_PARENT1_NAME="..."
   CONFIG_WATCH_PARENT2_NAME="..."
   ```

   Do this in your private copy only.
3. Build:

   ```sh
   cd esp32
   tools/muse/board.sh build watch-206
   ```

   A warning about a missing SDK token is fine. The token is only for Muse.
4. Plug in the watch and **back up what is on it**. This is the only way back to the factory firmware:

   ```sh
   python -m esptool --chip esp32s3 -p PORT -b 921600 read-flash 0 0x2000000 factory-backup.bin
   ```

   `PORT` looks like `/dev/cu.usbmodem1101` on a Mac and `/dev/ttyACM0` on Linux. The command also prints the watch's
   `MAC`. Write it down.
5. Flash it: `tools/muse/board.sh flash watch-206`

## 4. Connect the two

1. On the watch, open Apps > Settings > Wi-Fi, pick your network and type the password. It must be a 2.4 GHz network with
   a password.
2. Open a ten-minute window on the server for a new watch:

   ```sh
   curl -X POST -H "X-Admin-Key: YOUR_ADMIN_KEY" "https://YOUR-SERVER/admin/enroll?minutes=10"
   ```
3. Give the watch its address and its own key. `WATCH_ID` is the MAC from before, in lower case without the colons.

   ```sh
   pip install pyserial
   python tools/watch/setup.py PORT send ">watch_url=https://YOUR-SERVER"
   python tools/watch/setup.py PORT enroll https://YOUR-SERVER WATCH_ID
   ```
4. On the watch: Settings > Sync now. Your Sheet's rows should appear in Today.

## 5. Try it before you hand it over

- Tick a job on the watch. A peanut should appear.
- Change a row in the Sheet, then Sync now. The change should show.
- Record a message to a parent. The email should arrive within a couple of minutes.
- Wear it for a day yourself.

## Later

- **Updates over Wi-Fi.** In your private copy, set the Actions variable `WATCH_SERVER` to your server's address and the
  secret `WATCH_ADMIN_KEY` to your admin key, then run the "Watch firmware" workflow. The watch installs an update only on
  the charger, above 50%, and goes back to the old version if the new one cannot start and sync.
- **WhatsApp.** [whatsapp-setup.md](whatsapp-setup.md).
- **A calendar on the School screen.** [server README](../server/README.md#the-family-calendar).

## When something is wrong

| What you see | Try |
|---|---|
| The list never changes | `python tools/watch/setup.py PORT send ">watch"` shows the watch's state. Check the address and key |
| An email about the Sheet | It names the row and the reason. The watch keeps the last good version until you fix it |
| The Wi-Fi is not listed | The watch cannot see 5 GHz networks, and leaves out ones with no password |
| You want the factory firmware back | `python -m esptool --chip esp32s3 -p PORT write-flash 0 factory-backup.bin` |
