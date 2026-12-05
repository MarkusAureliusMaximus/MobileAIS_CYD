> Developer notes carried over from the original project README (v0.7.3). Some entries are written as a build log for the author's own unit and bench setup. See the top-level README for the short version.

# MobileAIS_CYD — mobile AIS site-survey logger

New mobile logger for the **ESP32-2432S028R "Cheap Yellow Display" (CYD)**.
It reads the AIS radio's RS-232 NMEA, logs every raw line to microSD in the same
format as the old `ais_logger` (XIAO ESP32-C3), and shows a live touchscreen dashboard.

Status: **v0.7.3** (2026-11-28) adds PING to the web page with browser games. **v0.7.2** (2026-11-27) fixes PING staying asleep while the radio is busy. **v0.7.1** made PING's level, XP, badges and outfits **survive a brownout** (A/B NVS slots with a CRC, a 60 s XP save, and an SD mirror). **v0.7** added an **AIS server forwarder** and **fixed the screen freezes**.
**v0.6** added a **coverage MAP**, a **best-spot finder** (MARK now saves per-spot stats), **GPX tracks** on the SD card,
and **PING badges, a travel diary, mini-games and outfits** (see "v0.6" below). 
**v0.5** (flashed and running on Markus's board) added **PET**, a little creature under MORE > PET that lives on your AIS data. v0.4.1 fixed the blank screen: this unit has
an **ILI9341** panel, not the ST7789 most two-USB CYDs have. v0.4 added GPS week-rollover correction, and a clock
from AIS base stations when the radio GPS has no fix.
v0.3 added current-run stats, vessel details, a past-runs browser for the SD card, and the same on the web page.
Compile-checked (ESP32 core 3.3.10, LovyanGFX 1.3.0, SdFat 2.3.0, **Huge APP** partition) and the run-summary code is
unit-tested against two real logs.

Set up for Markus's unit: **SM1610-4 at 115200 baud**, ZDA on, MAX3232 at 3.3 V, and the **two-USB** CYD, which has an **ILI9341 panel, not inverted, backlight IO21** (`CYD_PANEL_ST7789 0`).
**Logging always comes first.** The UART is read between every UI, Wi-Fi and SD-scan step, and slow jobs back off
when the radio backlog builds up.

---

## 1. How to get RS-232 into the board

**Use your RS-232→TTL adapter. Never connect the radio's RS-232 line straight to the CYD.**
RS-232 swings about ±5 to ±12 V. The ESP32 pins take 0–3.3 V only, so a direct connection can kill the pin or the chip.

The adapter must give **3.3 V TTL**:
* **MAX3232** boards (most common, often with a DB9) run from 3.0–5.5 V. Power them from the
  CYD's **3.3 V** and their TTL output is 3.3 V. That's what you want.
* A **MAX232** board (no "3") needs 5 V and outputs 5 V TTL. In that case, put a divider on its
  TXD before IO27 (for example 2.2 kΩ in series and 3.3 kΩ to GND), or swap in a MAX3232 board.

Your old XIAO logger already ran a TTL board at 3.3 V. If it's the same adapter, you're set.

### Use connector CN1, so the whole adapter is on one plug

CN1 is a 4-pin 1.25 mm Molex PicoBlade ("JST 1.25", the cable usually comes with the board):

```
            CYD  CN1                       RS-232 <-> TTL adapter (MAX3232)
        +-----------+                     +---------------------------+
        |  GND      |---------------------| GND                       |
        |  IO22 (TX)|-------------------->| RXD  (TTL in, optional)   |      DB9 to radio
        |  IO27 (RX)|<--------------------| TXD  (TTL out)            |====[ RS-232 TX/RX/GND ]==== AIS radio
        |  3.3V     |---------------------| VCC  (3.3 V!)             |
        +-----------+                     +---------------------------+

  12 V vehicle --[ 12V->5V USB buck / car USB charger ]--USB cable--> CYD micro-USB
```

| CYD pin | Where | Connect to | Note |
|---|---|---|---|
| GND | CN1 pin 1 | adapter GND | common ground (the DB9 ground also goes to the radio's ground) |
| IO22 | CN1 pin 2 | adapter RXD | optional, ESP32 TX. Not needed for logging |
| **IO27** | CN1 pin 3 | **adapter TXD** | **UART2 RX**, radio data comes in here |
| 3.3V | CN1 pin 4 | adapter VCC | MAX3232 only draws a few mA |

Alternative RX pin: **IO35** on **P3** (input-only, no pull-up, fine for RX). Set `AIS_RX_PIN 35` in `config.h`.

**Don't use these:**
* **P1 (TX/RX = IO1/IO3)** is UART0, wired to the on-board CH340 USB-serial. The radio would collide with
  the USB port, and flashing would break while it's plugged in. Use P1 only for its **VIN (5 V) and GND**.
* **IO21 on P3** is the display backlight.

**DB9 side.** The adapter's DB9 RX has to land on the radio's TX. If you see nothing, try a null-modem
adapter or gender changer, since that's the usual DTE/DCE mismatch. Only TX, RX and GND are needed.

**Baud.** The SM1610-4 runs **115200** (the same as the old logger), so that's the default. You can
change it on the **SET** page (4800 / 9600 / 38400 / 57600 / 115200), and the setting is saved.

### Power in the vehicle
* Don't put 12 V on the board. Use a 12 V→5 V USB buck converter or car USB charger into the micro-USB port,
  or 5 V into **P1 VIN/GND**.
* Typical draw is about 100–200 mA with the backlight on.
* On a **2-USB** board the USB-C port has no CC resistors, so a USB-C to USB-C charger may not power it.
  Use micro-USB or a USB-A to USB-C cable.
* If the radio and the CYD share the vehicle ground and you get noise or errors, power both from the same
  supply, or use an isolated USB buck.

---

## 2. What the firmware does

* **UART2** RX on IO27 with a 16 KB buffer (carried over), at a configurable baud.
* **Every line is checksum-checked.** Good lines are written raw, byte-for-byte, to the SD card.
  Bad ones are counted and dropped, the same as the old logger. Set `LOG_BAD_CHECKSUM 1` to keep them.
* **Files:** `ais_YYYYMMDD.txt` named by Pacific date, the same names, CRLF lines and `# MobileAIS-CYD 0.4  <time> PT`
  session header as the old logger. AIS Survey already skips `#` lines. Before the radio supplies a date,
  data goes to `ais_pending.txt`. At midnight PT it rolls to a new file.
* **Clock** comes from the radio's **$xxZDA** or **$xxRMC** (GGA has no date, so it's only used for position),
  or from AIS base stations when the radio GPS has no fix (see *GPS date and clock* below). It's set at the
  first trusted date and re-synced every 10 minutes. It needs a full 6-digit `hhmmss`, so a time
  like `00000.01` is rejected (the same lesson as the AIS Survey 1.5.8 duration bug).

### GPS date and clock (v0.4)
The clock decides the file name (`ais_YYYYMMDD.txt` by Pacific date) and the summary dates, so the board is careful
about which dates it believes:

1. **GPS week-number rollover.** GPS counts weeks in 10 bits, so radios with old GPS firmware report a date
   1024 weeks (7168 days, ~19.6 years) too early, e.g. 2007-04-09 for 2026-11-23. Position and time of day are fine.
   Any date before the floor gets +1024 weeks, repeatedly, until it's at or after the floor.
   The floor is the **firmware build date minus 365 days**, so it works for about 18 years after you build;
   just rebuild once in a while. The same correction is used for the clock, the file names and the SD summaries.
2. **A GPS date only counts with a position fix** (GGA quality > 0 or RMC "A" in the last 10 s). A receiver with no
   fix free-runs from a default date and time. Your 11/23 Kensington log is that case: 1980-04-01, with the time
   1 h 35 min off, and no fix all day. Adding 1024 weeks to a 1980 date gives 2039, so the board doesn't "correct" those.
   The position is always used whenever there is a fix, whatever the date says.
3. **No fix? Use AIS base stations.** Type 4 (and 11) messages carry the station's UTC date and time. The board uses
   them when **two different stations agree within 15 s** (one station alone could be wrong), with the same rollover
   correction, because some stations have rolled-over GPS too. Base-station time is only used while the radio GPS
   isn't giving trusted dates.
4. **Cross-check.** If the GPS date (after correction) is more than a day off from the base stations, it's ignored.

What you see:
* Log file: `# GPS rollover corrected +1024 weeks` written once into each log file when the correction is in use,
  or `# Clock from AIS base station time (radio GPS has no fix)`.
* DASH: **GPS date corrected** (or **clock: AIS base stn**) in yellow next to the position line.
  MORE: `GPS date corrected +1024w` (or the clock source). Web page header and summaries: the same, plus "Date from …".
* Until there's a trusted date, data goes to `ais_pending.txt`, as before.
* `.sum` files are now version 2. Old v0.3 summaries on the card are rebuilt automatically.
* **Flush** every 25 lines or 5 s. `/status.txt` is rewritten every 60 s. If the card fails, it remounts every 20 s.
* **RGB LED:** green flicker for each AIS message, slow blue while there's no time yet, fast red when there's no SD card.
* **Speaker:** a short chirp for each new MMSI (off by default) and a beep on MARK. Plug a small speaker into P4/SPEAK.
* **Header (every page):** clock (PT), Wi-Fi bars (green when on a network, yellow when it's running its own AP,
  grey when off), **GPS OK / NO GPS** (radio fix in the last 10 s), and **SD LOG / NO SD** (yellow if there have been write errors).

### Touchscreen menu map (320×240 landscape)

```
Bottom bar (always):  DASH | RUN | SHIPS | LOGS | MORE | MARK(red)

DASH ── tiles: AIS msgs · msg/min · vessels · max NM
        last MMSI + age, channel A/B bar, file / size / SD free / bad count,
        radio GPS position + sats, 30-minute msgs/min bar chart

RUN ─── current run: started (PT) + run time, vessels, sentences ok/bad (%),
   │    AIS sentences vs whole messages, msgs/min now/avg/peak, ch A/B (% A + bar),
   │    own position source, max range (+MMSI), last range, ignored range reports,
   │    marks, sessions, logged time, file + size, SD free of total
   └─ TYPES > ── message-type breakdown (count, %, bar), busiest first ── < RUN

SHIPS ─ sort: RECENT | MSGS | RANGE, 5 per page, ^ / v scroll
   │    row: MMSI, name (from type 5/24/19/21), msgs, range, age
   └─ tap a row ─ VESSEL detail: name, first/last heard, msgs (A/B), last type,
                   types seen, position, SOG/COG, range + max ── < SHIPS

LOGS ── files on the SD card (newest first): name, size, LIVE tag on today's file,
   │    headline (ships · logged time · max NM or "no fix" · marks), or "summarizing n%"
   │    REFRESH, ^ / v scroll
   └─ tap a file ─ LOG SUMMARY: date, vessels, sentences ok/bad, AIS msgs,
        │          msgs/min avg/peak, ch A/B, own pos, max/last range, marks, sessions, logged time
        │          TYPES / STATS toggle
        ├─ HEAD / TAIL ─ RAW view: 11 lines, HEAD | PG UP | PG DN | TAIL | BACK
        └─ < LOGS

MORE ── LIVE NMEA ── last 12 raw sentences, newest at the bottom
   │    WI-FI ────── scan list / keyboard / saved networks (see Wi-Fi below)
   │    PET ──────── your AIS creature: tap it to play, tap its name to rename it
   │     ├─ PLAY ──── games menu: CATCH (falling live packets) | NEAREST? (which real ship is closest/farthest)
   │     ├─ STYLE ─── outfits: tap one to wear it, locked ones show what unlocks them
   │     ├─ BADGES n  22 badges, tap one to see how to earn it
   │     └─ DIARY ─── this trip (live) + the last trips from diary.csv
   │    MAP ──────── coverage map around you: + / − / AUTO zoom, VIEW = COVER | HEAT | TRACK
   │    SPOTS ────── current + last visit, ranked best spots (SORT score/range/ships/rate/newest, page)
   │     └─ tap a row ─ SPOT detail: coverage outline, best range + MMSI/name, ships, rate, bases,
   │                    sectors, visits, first/last time ── MAP | < SPOTS
   │    SETTINGS ─── radio baud, new-ship beep, brightness, Web login (keyboard, empty = off),
   │                 CAL TOUCH, < MORE
   │    NEW SESSION  starts a new header/session in the log (needs a second tap); also starts a new GPX segment
   │    GPX: ON n pt  turns the GPX track on/off (saved), shows points written this boot
   └─   info: web URL, web login on/off, TCP clients, firmware, heap (min), RX pin + baud

DASH extra (v0.6): the chart title row shows the nearest best spot ("#2 1.3NM NE" or "at spot #2");
                   tapping the GPS line / chart opens MAP

MARK (any page) ── writes `# MARK n <time> <lat,lon>` into the log, beeps, counts in the run stats,
                   and (v0.6) closes the current spot visit: a popup shows its summary and rank,
                   a row goes into /spots.csv, and a new MARK visit starts here
```

Screen mockups rendered from this exact UI code are on the build box in `mockups/` (see the end of this file).

### Current-run stats: how they're counted
* **Sentences ok / bad:** every line with a valid NMEA checksum, against those that failed. Bad lines aren't logged.
* **AIS sentences vs messages:** `!AIVDM/!AIVDO` sentences, and whole messages (multi-part messages count once).
* **Vessels:** unique MMSIs this run (up to 2048 counted). The detailed table keeps 256 vessels; when full, the least recently heard is replaced.
* **msgs/min:** *now* = last 60 s, *avg* = messages ÷ logged minutes, *peak* = busiest clock minute.
* **Logged time** is the time actually covered by data, from the radio's ZDA/RMC clock. Gaps over 2 minutes
  (radio off, moving between sites) aren't counted. It matched AIS Survey 1.5.8 exactly on both test logs.
* **Range** is a cheap on-board estimate, from the vessel's reported position (types 1/2/3, 4, 9, 11, 18, 19, 27) to the
  radio's GPS position (GGA/RMC). To keep bad positions out, a report counts only if it's **≤ 200 NM** away and
  **within 5 NM of that MMSI's previous report**, and AtoN (type 21) is skipped since many are virtual.
  It's a sanity number for the survey, not a replacement for AIS Survey's analysis
  (on the 11/23 log it gives 78.6 NM, where AIS Survey's phantom filtering gives 55.7 NM).
  With no radio GPS fix there's no range ("no fix").

### Past runs (LOGS) and summaries
* Every `.txt` in the card's root is listed (except `status.txt`), up to 64 files and names up to 40 characters,
  so PC logs copied onto the card work too.
* Each file is summarized **in the background** into `/sums/<name>.sum` (plain text `key=value`, readable on a PC).
  The scanner works in ~3 ms slices, pauses whenever the radio backlog passes 2 KB, saves a checkpoint every 2 MB
  (it resumes after a reboot instead of starting over), and writes via a temp file then rename, so a power cut can't leave a broken summary.
  A 65 MB day takes a few minutes to summarize and doesn't disturb logging.
* Today's file keeps logging. Its summary is refreshed whenever it's 64 KB or more behind (the row shows `+` while it's catching up).
* The RAW view reads straight from the file, so you can check the first or last lines of any log on the spot.

### Wi-Fi (WIFI page and web page)
The WIFI page is under **MORE > WI-FI**. Wi-Fi is **off by default**, and whether it's on or off is saved. It stays off until you tap **WIFI ON**.
That keeps RF away from the VHF radio and the SD card. TX power is set moderate (`WIFI_TX_POWER`).

**On the touchscreen (WIFI page):**
* **SCAN** runs an *async* scan, so logging never stops. The list shows each network's name, a lock icon if it's secured,
  signal bars and `*` if it's saved, strongest first. Use **^ / v** to scroll.
* **Tap a network:**
  * Saved or open networks connect right away.
  * Secured networks open the **on-screen keyboard**: abc/ABC shift (one-shot, like a phone), #+= symbols,
    space, DEL, **SHOW/HIDE** password, X to cancel, and JOIN.
* **OTHER** is for a hidden network. You type its name first, then the password.
* **SAVED** lists up to **5 saved networks**, each with **JOIN** and **FORGET** (tap twice to confirm).
  **NEW AP PW** makes a new random password for the logger's own access point.
* The status lines show progress ("Connecting to…", "wrong password?", "network not found"), the network, IP and dBm,
  or the AP's name, password and IP.

**How it connects:**
* At startup it tries the saved networks in turn, most recently used first, 15 s each.
* If none answer, it opens its own fallback **AP `MobileAIS-XXXX`**. XXXX comes from the board's MAC address. The password is random,
  made on first boot, stored on the board, and shown on the WIFI page.
* It retries the saved networks every 60 s, and reconnects by itself if the network drops.
* After it joins a network, the AP stays up for 2 more minutes and then turns off.
* **A new password is saved only after the connection works.** Credentials are kept in NVS (`Preferences`, namespace
  `wifi`). Nothing is hard-coded, and the web page never sends a password back out.
  Note that NVS isn't encrypted by default, so anyone who has the board and a USB cable could read them.

**Web page** at `http://mobileais.local`, the board's IP on your network (shown on MORE), or `http://192.168.4.1` on its AP.
On your phone's hotspot, join the board to the hotspot on the WIFI page, then open the IP shown on MORE
(`.local` names don't always work on phone hotspots). Tabs:
* **Run:** the same current-run numbers as the RUN page, plus the type breakdown and a big **MARK** button. Refreshes every 3 s.
* **Ships:** the vessel table, sortable by recent / messages / range, with name, type, channel, position, SOG/COG and range.
* **Past runs:** every log file with its summary, a **Download** link (streams the whole file), and **Head / Tail** raw views.
* **Wi-Fi:** the same scan list, password box with "show password", Connect, saved list with Connect/Forget, Wi-Fi on/off.

**Web login (optional, off by default).** On **MORE > SETTINGS > Web login**, type a password (leave it empty to turn it off).
Then the browser asks for user **`admin`** and that password (HTTP Basic). It's stored in NVS, never in the code.
On plain HTTP it only keeps casual users out; it's not strong security. Without it, anyone on the same network (or on the AP,
which needs its password) can see the data and change the Wi-Fi.

JSON endpoints: `GET /api/run`, `GET /api/vessels?sort=recent|msgs|range`, `GET /api/logs`, `GET /api/log?name=`,
`GET /api/raw?name=&from=head|tail&bytes=`, `GET /download?name=`, `POST /api/mark`, `GET /api/status`,
`GET|POST /api/scan`, `POST /api/connect` (ssid, pass), `POST /api/forget`, `POST /api/wifi`.

* While a file downloads, logging carries on (the UART is serviced between every chunk), but the screen and other
  web requests wait until it's done. A 65 MB file takes a few minutes over Wi-Fi.
* Joining a new network from the AP can drop the page for a moment, because the AP follows the new network's channel.

**NMEA TCP feed:** whenever Wi-Fi is up, every good sentence is streamed on **port 23** (up to 3 clients, for OpenCPN or a phone),
the same port as the old logger.

### PET (v0.5)
**MORE > PET** shows a small Tamagotchi-style creature (default name **PING**) that lives on the radio data.
The left side is the animated creature (about 4 frames per second; only the pet area is redrawn) over the sea, with a speech bubble.
The right side shows its name, stage and level, the XP, FOOD, JOY and ENERGY bars, progress to the next stage, and its lifetime counts.

* **FOOD**: packets feed it (+1 per 15 packets). It slowly gets hungry with no data (−1 every 30 s).
  On a busy coast it stays full and has "snack time" bursts where it munches packets.
* **JOY**: every new MMSI (+4), range records (+15), and steady traffic (+1 per 500 packets). It slowly gets bored (−1 every 45 s).
* **ENERGY**: it gets tired after about 2 h awake, naps about 6 min, and falls asleep (Zzz) when the radio is quiet for 3 min
  or overnight (00–05 PT) with no data. Only big news (a WHOA range record or evolving) wakes it from a nap.
* **XP and level**: +1 per 50 packets, +10 per new vessel, +2 for base stations (at most once a minute),
  +100 for a lifetime range record (+20 for a run record of 5 NM or more), +50 for evolving. Level n needs 40·(n−1)² XP.
* **Moods**: content, happy, eating, excited (new ship), WHOA (range record), level up, evolving, giggly (you tapped it),
  hungry, bored, sleepy, asleep, sick (10 or more bad checksums in a minute), grumpy (data flowing but no SD card, with a "SD?" cloud).
* **Chirps** for new ships, level-ups and evolving, only when the new-ship beep is on in SETTINGS.
* Its antenna blinks green on every packet. The speech bubbles are AIS-themed ("New friend: ENDEAVOR!", "WHOA! 78.6 NM! Record!",
  "AIVDM is my fave", "I'm up! Ships?").

Evolution is by **lifetime** packets **and** unique vessels met (both needed):

| Stage | Packets | Vessels | Look |
|---|---|---|---|
| Egg | 0 | 0 | egg that wobbles and cracks, eyes peek out |
| Hatchling | 1,000 | 0 | in half a shell |
| Buoy Pup | 50,000 | 50 | round pup with flippers |
| Deckhand | 300,000 | 200 | sailor hat and neckerchief |
| Captain | 2,000,000 | 800 | captain's cap, badge, gold stripes |
| Sea Dragon | 10,000,000 | 2,500 | wings, spikes, horns and a crown |

On the 11/23 log (15 h, 879k packets, 1,055 ships) a new pet hatches within a minute, is a Buoy Pup at 0.8 h, a Deckhand
at 5.3 h, and ends the day at level 28. Captain takes a few busy days, and the Sea Dragon is for a long-term logger.
The state is saved in NVS (namespace `pet`) every 5 minutes and right away on level-up, evolving or a rename,
at most once every 30 s, so a power cut loses at most 5 minutes of pet life.
The pet runs once a second in the loop, never blocks, and does nothing while the radio backlog is high.
Its 160×140 drawing buffer (about 45 KB) only exists while the PET page is open.
The web page's Run tab has a pet card, and `/api/run` includes a `pet` object.

### v0.7.3: PING on the web page, browser games, captive portal
- **PING page:** `http://<board IP>/ping` (or the PING tab on the dashboard). It shows the live pet drawn on a canvas with the same art as the screen (stage, mood, outfit, bubbles), plus level, XP, food, joy, energy, growth, badges, and the sleep reason. It polls `/api/pet` (about 600 B of JSON) every 1.5 s.
- **Games (laptop/phone, keyboard + mouse/touch):**
  - **CATCH:** 30 s. Click the falling packets, or move the net with the arrow keys or A/D. Space starts a round. Live AIS packets fall in as their message type.
  - **NEAREST?:** pick the closest of 3 real ships with keys 1/2/3; Enter goes to the next question. With no GPS fix it asks which ship is FASTEST instead.
- **Anti-cheat:** the board issues the round id and keeps the answer and start time itself. It accepts one result per round, and a Catch round must last 29 s or more. The score must be at most 2 x caught + 6, caught at most 60, and the score is capped at 75. Game posts are limited to one per 0.6 s. XP goes through `petGameScore()`: the same 60 XP/hour cap and the same A/B NVS + SD save as the touchscreen games.
- **Outfit picker:** `/api/outfits` and `/api/outfit` (the board checks the unlock, then saves at once).
- **Lightweight:** pages are gzipped in flash (`web_assets.h`, regenerate with `python3 tools/gen_web_assets.py`). The dashboard is 7.7 KB and /ping is 8.6 KB, sent in 1.4 KB pieces with an AIS UART pump in between.
- **Wi-Fi:** the WI-FI screen shows the full `http://` address in big text. On the fallback AP, a captive-portal DNS sends phones and laptops to 192.168.4.1 automatically. Serial prints a `wifi=` status line every 60 s and on every change. mDNS advertises `_http._tcp`.
- **RAM:** +376 B of static RAM. The captive DNS uses the AsyncUDP task (about 4-5 KB heap), started only the first time the AP comes up. Replies use a 1 KB stack buffer or a short String.

### v0.7.2: PING wakes and eats when AIS is flowing
v0.7.1 could leave PING looking asleep with a live radio. Once it entered deep sleep (a low-energy nap, or night mode on a 1-second gap in traffic) it stayed asleep until energy reached 80, about 6 minutes, and the eating animation was suppressed the whole time. Packets still incremented food in the background, but the PET page showed zzz.

v0.7.2: deep sleep only after 3 minutes with no AIS. The first packet wakes it. Night (00-05 PT) is just a quieter watch: it only naps when the radio is quiet, and the panel says "zzz night mode until 05:00 PT" or "zzz no traffic". Low energy while traffic is flowing looks sleepy and it keeps snacking (energy even ticks up slowly). Any recent packet shows the eating animation, even with a full food bar.

### v0.7.1: PING save is brownout-safe
A power cut (or a brownout mid-write) can no longer wipe PING back to a new egg. Before v0.7.1 the pet was a single NVS blob (`pet/s`, `pet/x`) with no CRC: if `getBytes` came back the wrong size or a truncated write, boot treated it as "no pet" and started over at level 1. Level-ups also had a 30 s wear guard that could skip the save, and XP was only flushed every 5 minutes.

v0.7.1 writes two slots (A/B) with a sequence number and a CRC32. A mid-write can only damage the slot being written; boot loads the best *valid* copy (highest XP / ships, never a lower level). The old `s` / `x` keys are still read if A/B are missing, so a v0.7 pet carries over. An SD mirror (`/pingA.bin`, `/pingB.bin`) is updated on level-up, badge, outfit and at most every 60 s (skipped when the radio is backed up). After the SD card mounts, a newer/higher SD copy is adopted, written back to NVS, and a `# PING restored from ...` line goes into the log. Boot prints `PING: loaded Lv N ... from NVS-A (seq …)` (or `new pet` / `restored from SD-A`).

XP and stats save at most every 60 s if they changed. Level-up, evolve, rename, badge and outfit saves happen immediately (no wear guard that can drop them). Two ~50–700 B NVS writes a minute, alternating slots, is well within the flash rating (years).

### v0.7: AIS server forwarder, no more freezes
**Forwarder.** While on Wi-Fi, every valid NMEA line goes to the remote AIS server, as the old `ais_logger` did:
**TCP 208.200.251.186:3044**, the raw line + CRLF, with no login or station ID. Bytes the server sends back go to the radio on IO22
(the old logger's "mux" behavior; you can turn that off). It uses a non-blocking socket: the connect times out after 2 s, the retry
backoff goes 5 s → 10 → 20 … up to 2 min, and a server that stops reading for 30 s is dropped and reconnected. Lines wait in a 4 KB RAM ring
(about a minute of traffic); when it's full the oldest lines are dropped and counted. After 60 s down the ring is cleared, so the server never gets
a stale backlog. Raw NMEA has no timestamps, so a backfill from ais_pending.txt would look like live traffic to the server; it isn't done.
Set the host, port, on/off and radio passthrough on the web page (Wi-Fi tab > AIS server). They're saved in NVS (`fwd`). Status shows on DASH
(under LAST), on the web Run and Wi-Fi tabs, and in the serial status line (`srv= sent= drop=`).

**Freeze fixes.** Nothing in the loop waits on the network or does a long SD job any more:
* The NMEA TCP feed (port 23) used `WiFiClient::println`, which in ESP32 core 3.x can block **up to 10 s per write** when a client stops
  reading (a sleeping phone app, a dropped hotspot). Now it uses non-blocking `send()`: a full buffer skips that line for that client,
  and a client that hasn't taken a line for 30 s is dropped.
* The SD free-space count (`freeClusterCount`) read the whole FAT in one go (MBs on a big FAT32 card) **every 3 min**, and every
  15 s while unknown. Now it counts 4 FAT sectors per loop in the background (the first count took 20 s of background time on this card) and
  repeats every 10 min. exFAT still uses the library's quick bitmap count.
* With no SD card, each remount try made two `sd.begin()` attempts, each waiting for SdFat's init timeout, every 20 s. Now it's one attempt
  per try (16 and 4 MHz alternating), backing off to 60 s after 4 misses, and the time is printed.
* The LOGS summarizer's 24 KB vessel set is freed 30 s after its last job, so PET and MAP get their buffers.
* **Loop timing:** each loop section is timed, `SLOW <section> <ms>` is printed for anything over 250 ms (with the page number for UI),
  and the status line shows `loopmax=<ms>(<section>) rxpeak=<bytes> rxerr=<n>`.

### v0.6: MAP, best spots, GPX, PING explorer
Everything here uses the **radio's own GPS** (GGA/RMC) for position and its ZDA/RMC clock for time.
No GPS fix means no map position, no GPX points and no travel badges. Logging and stats still work.

**Coverage MAP (MORE > MAP)**
* **COVER** draws the farthest report in each of 36 × 10° sectors as a shaded polygon around where you are,
  and labels the farthest ship. **HEAT** shows the number of reports per sector in 8 range bins (2/5/10/15/20/30/45/45+ NM),
  from blue (few) to red (many). **TRACK** shows the track this boot and the best spots, and AUTO fits them.
* Ship dots are the 64 most recently heard vessels with a position from the last 15 min, colored by age.
  Spots are orange dots labeled with their rank.
* The coverage resets when you move more than 1 NM from where it started, so it's always "coverage from here".
* The map is drawn into a 4-bit (16-color) 320×184 sprite (29,440 B) **only while MAP is open**. It's created only
  if the largest free heap block is over 59 KB. Otherwise it draws straight to the screen (a little flicker, no buffer).
  It redraws once a second.

**Best spots (MORE > SPOTS, and MARK)**
* A **visit** starts at every fix. It qualifies as a spot after 3 min within 0.3 NM. Leaving the 0.3 NM circle closes
  it, and MARK closes it on demand and starts a new "mark" visit. A closed visit has: minutes, ships (all, and in its
  first 15 min), msgs, msgs/min, best range + MMSI, base stations (type 4), bad checksums, sectors heard,
  and a 36-sector range outline.
* Every closed visit becomes one row in **/spots.csv**. The best 16 spots are kept in NVS ("spot book"), ranked by
  **score = 2 × best range NM + ships in the first 15 min + msgs/min ÷ 10**. Visits within 0.3 NM of a saved spot
  merge into it (best values kept, visits and minutes added). A new spot replaces the weakest one when the book is full.
* /tracks/spots.gpx is rewritten (tmp + rename) with the ranked spots as GPX waypoints, so you can open them in
  Google Earth, OsmAnd or any GPX viewer.
* The open visit is checkpointed to NVS every 5 min, so after a power cut it's closed and saved at the next boot.

**GPX track (/tracks/trk_YYYYMMDD.gpx, UTC date)**
* GPX 1.1, one `<trk>` per day file, a new `<trkseg>` per power-up or NEW SESSION. Points only with a fix:
  the first fix, then every 20 m moved (at least 5 s apart), or every 60 s when parked.
  Each point has `<time>`, `<sat>` and `mais:` extensions (msgs/min, ships this run, best range NM).
* **Power-loss safe:** every point is written over the closing `</trkseg></trk></gpx>`, which is rewritten after it.
  The file is flushed every 10 points or 30 s. At the next boot, if the end is missing or cut, the file is cut back to
  the last whole point and closed properly (a `# GPX track repaired` comment goes into the log). If it can't be
  repaired it's renamed `_bad`. Turn it off with MORE > GPX.

**PING explorer, diary, games and outfits**
* **22 badges** (+75 XP and +20 joy each): First Fix · Wanderer / Explorer / Navigator / Cartographer (5/25/100/500
  areas of about 1 km) · Far / Long / Legend Ear (a ship at 25/50/75 NM) · Base Collector (5 base stations in a trip) ·
  Road Trip (50 km in a trip) · Voyager (500 km in total) · Night Owl (30 min of packets 00–04 h) · Early Bird (10 min, 05–06 h) ·
  Busy Harbor (1,000 msgs in a minute) · Crowd Pleaser (300 ships in a trip) · Spot Hunter (5 spots) · Marksman (10 MARKs) ·
  Clean Signal (1 h with no bad checksums) · Marathon (12 h in a trip) · Packet Catcher (30 in Catch) · Sharp Eye
  (5 right in a row in Nearest) · Here Be Dragons (become a Sea Dragon).
* **Travel diary:** a trip runs from power-up to power-off. At the next power-up it's written to **/diary.csv**:
  hours, km, packets, ships, bases, best range + ship, spots, MARKs, new areas, badges, level and stage, and start/end
  position. Quick reboots (under 5 min with no packets) are skipped. MORE > PET > DIARY shows this trip live,
  and the last trips.
* **Games (PLAY):** **CATCH**: a 30 s round where every real AIS message drops a packet with its type.
  Static data (types 5/24/21) is gold (+3), bad checksums fall as red (−2, don't tap), and quiet radio gives practice
  packets. **NEAREST?**: 3 real ships heard in the last 10 min, pick the nearest (or farthest). The answer shows the
  real distances. Games give at most 60 XP an hour, they never touch logging, and the radio is still read between frames
  (50 ms).
* **Outfits (STYLE):** bow tie (Lv 3), sunglasses (Lv 6), VHF headset (Far Ear), scarf (Lv 10), holiday hat (Lv 12),
  pirate hat (Road Trip), life vest (Marathon), explorer hat (Explorer), gold antenna (Lv 25), party hat (Packet Catcher),
  monocle (Sharp Eye), crown (Legend Ear). Hats replace the stage's own hat.

**Web page (v0.6)**: a **Map** tab (canvas from `/api/map`: coverage, ships, track, spots; streamed in about 1 KB pieces),
the spots table, links to spots.csv / spots.gpx and every GPX track. A **PING** tab (pet, badges, diary table).
New endpoints: `/api/map`, `/api/files`, `/file?name=` (only spots.csv, diary.csv and tracks/*.gpx), `/api/diary`, `/api/ping`.

**Memory budget (v0.6)**

| | v0.5 | v0.6 | Notes |
|---|---|---|---|
| Flash (app) | 1,243,219 B (40%) | **1,301,295 B (41%)** of 3,145,728 | Huge APP partition: 1.8 MB to spare |
| Static RAM (globals) | 72,204 B | **79,692 B (24%)** | +7.5 KB: survey state 4.4 KB (coverage 664 B, 256-point track 2 KB, spot book 1.2 KB, open visit 176 B), area bitmap 512 B, diary rows 528 B, games 0.6 KB, CSV rows waiting for SD 352 B |
| Free heap at boot, Wi-Fi AP on | 124,004 B (measured) | ≈ 116.5 KB (estimate: v0.5 − 7.5 KB) | check the serial status line: `heap= min= big=` |
| MAP open | — | ≈ 87 KB free | 29,440 B sprite, only while MAP is open, only if the largest block > 59 KB |
| PET open | ≈ 79 KB free | ≈ 72 KB free | 160×140 16-bit buffer (44,800 B), only while PET is open (never at the same time as MAP) |
| Games / STYLE / BADGES / DIARY | — | no buffers | drawn straight to the screen; DIARY reads a 3 KB tail once per full redraw |
| Worst case | — | ≈ 39 KB free | PET open + LOGS summarizer MmsiSet (≈ 24 KB) + a web request (≈ 8 KB, e.g. `/api/diary`'s 6 KB tail) |

Heavy history stays on the SD card (spots.csv, diary.csv, GPX). RAM holds only fixed-size buffers: 36-sector coverage,
256 track points (when full, every second point is dropped and the spacing doubles, starting at 30 m), 16 spots, 64 map dots.

**NVS keys and flash wear**: `survey/book` (16 spots, 1,160 B, at most once a minute when changed), `survey/sc` (open visit,
every 5 min), `survey/gpx` (on/off), `pet/x` (badges/outfit/totals, on change, at most every 10 s), `pet/c` (512 B area bitmap,
with `pet/x` when a new area is seen), `pet/t` (trip checkpoint, every 5 min), `pet/tp` (up to 2 finished trips waiting
for the SD card). A 15 h test day wrote about 70–90 KB to NVS. Spread over the NVS pages, that's roughly a dozen erases per
page per day, far below the flash's 100,000-cycle rating (decades).

### Files
| File | What |
|---|---|
| `MobileAIS_CYD.ino` | setup/loop, UART, sentence handling, clock, MARK, LED/beep; loop keeps the UART first |
| `config.h` | **all pins and options**: panel type (`CYD_PANEL_ST7789 0` = ILI9341), RX pin, baud, SD, Wi-Fi TX power and TCP port |
| `ais_core.cpp/.h` | shared analysis: message decode (type, position, names), run summary, range rules, `.sum` format. Plain C++, unit-tested on a PC |
| `stats.cpp/.h` | live run stats: per-second/minute history, vessel table, sorting |
| `logs.cpp/.h` | SD log index, background summarizer, raw head/tail reads, download streaming |
| `sdlog.cpp/.h` | SdFat logging (the old logger's file/flush/status logic) |
| `nmea.cpp/.h` | checksum, AIVDM/AIVDO header (fragment, channel, type, MMSI), ZDA/RMC/GGA |
| `ui.cpp/.h` | page framework, header, bottom bar, DASH, MORE, LIVE, SETTINGS, touch dispatch |
| `ui_run.cpp` | RUN, TYPES, SHIPS, VESSEL, LOGS, LOG SUMMARY, RAW pages |
| `ui_wifi.cpp`, `ui_common.h` | WIFI page and on-screen keyboard; shared drawing helpers |
| `pet.cpp/.h`, `ui_pet.cpp` | PET logic (stats, XP, moods, NVS save), and its drawing and touch |
| `geo.cpp/.h` | plain C++ survey math: bearings, coverage sectors, decimated track, odometer, spot visits + ranking, GPX/CSV text. Host-tested |
| `survey.cpp/.h` | MAP/SPOTS/GPX glue: visits, MARK, GPX writer + repair, spots.csv/spots.gpx, NVS checkpoint, SD file helpers |
| `pet_explore.cpp` | badges, outfits, areas, trips and diary.csv, game XP |
| `ui_map.cpp` | MAP, SPOTS and SPOT pages, DASH spot hint |
| `ui_games.cpp` | PLAY (Catch, Nearest?), STYLE, BADGES, DIARY pages |
| `forwarder.cpp/.h` | remote AIS server forwarder (non-blocking socket, ring, backoff, NVS settings) |
| `web.cpp/.h` | web page (tabs) and JSON API, optional login |
| `wifi_mgr.cpp/.h` | saved networks in NVS, async scan, non-blocking connect/reconnect, fallback AP, TCP feed |
| `display_cyd.h` | LovyanGFX config for the CYD (ILI9341, or ST7789 if `CYD_PANEL_ST7789 1`). No library User_Setup to edit. The backlight is driven by `ui.cpp` |

---

## 3. Build settings (Arduino IDE 2)

1. Install the library **LovyanGFX** (Library Manager, tested with 1.3.0). You already have **SdFat** 2.3.0.
   TFT_eSPI is not needed.
2. Board: **ESP32 Dev Module** (core esp32 3.3.10, already installed)
   * Upload speed 921600 (drop to 460800 if it fails)
   * Flash size 4MB, Partition Scheme **Huge APP (3MB No OTA/1MB SPIFFS)**. **Required since v0.3**:
     the sketch no longer fits the default 1.2 MB partition.
   * PSRAM **Disabled**
3. Panel: `CYD_PANEL_ST7789 0` (ILI9341) in `config.h`, which is right for your unit. The USB-port count doesn't tell the panel type:
   many two-USB CYDs use an ST7789. If a different CYD shows **inverted colors** (red looks cyan, black looks white), set it to 1.
   To check an unknown board, flash a small display-test sketch (not included in this repo). It cycles labeled test screens (A = ILI9341 BL21, B = ST7789 BL21, …).
   The backlight (IO21) goes fully on before the display starts, then dims with the ESP32's LEDC PWM. If that fails, it stays plainly on.
4. Port: the CH340 COM port. If no port shows up, install the CH340 driver.
5. On first boot it runs **touch calibration**: tap the arrow tips. To redo it, hold **BOOT** while powering on,
   or tap MORE > SETTINGS > CAL TOUCH.
6. Serial Monitor at 115200 shows a status line every 15 s.

Compile check (arduino-cli, esp32:esp32:esp32, PartitionScheme=huge_app, v0.5): **1,243,399 bytes of flash (39% of Huge APP's 3 MB, about 1.9 MB free) and 72,204 bytes (22%) of static RAM, no errors.** The vessel table (about 25 KB) is allocated at boot on top of that, and the PET page's 45 KB buffer only while it's open. v0.4.1 was 1,216,199 / 72,028 bytes, so the pet costs about 27 KB of flash.

### Flashing from a PC (board plugged in)

Then, in the IDE: board **ESP32 Dev Module**, Partition Scheme **Huge APP**, port <your COM port> (or whatever the CYD shows up as),
and Upload. Or from a command prompt:
```
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app MobileAIS_CYD
arduino-cli upload  --fqbn esp32:esp32:esp32:PartitionScheme=huge_app -p <your COM port> MobileAIS_CYD
```
If the upload can't connect, hold **BOOT**, tap **RST**, then release BOOT once "Connecting…" shows.

### Tests run on the build PC (v0.4)
The summary code (`ais_core`, the same file the board uses) was run against two real logs:

| | 11/23 ais_log (old receiver, with GGA) | 11/23 Kensington (SM1610-4) |
|---|---|---|
| VDM sentences | 878,989 | 614,996 |
| Unique MMSI | 1,055 | 298 |
| Logged time | 15.10 h (= AIS Survey 1.5.8) | 14.94 h (= AIS Survey 1.5.8) |
| msgs/min avg / peak | 969.9 / 1,538 | 685.9 / 756 |
| Max range | 78.6 NM (AIS Survey: 55.7 NM) | none: no GPS fix in the log |
| Dates (PT) | 2026-11-23 08:53 to 23:59, from radio GPS | 2026-11-23 09:03 to 23:59, from AIS base stations |
| Board would log to | `ais_20261123.txt` | `ais_20261123.txt` (clock set at line 241) |

* GPS rollover: 2007-04-09 becomes 2026-11-23 (+1024 weeks) for ZDA and RMC, and 1999-11-16 needs +2048 weeks.
  Every year from 1980 to 2025 lands inside the 1024-week window after the floor.
* A 1980 ZDA without a fix is ignored. A rolled-over date with a fix is corrected. Dates stop counting when the fix is lost.
* Base stations: one station, or the same one twice, isn't enough. A second station agreeing gives the date, a disagreeing
  one is ignored, and a 2039 "corrected" GPS date is overruled by the stations.
* Resuming a summary from a 40% checkpoint gives exactly the same result as one full pass (both logs, dates included).
* Vessel names decode (for example 367327250 ENDEAVOR).
* **Note on the SM1610-4 log:** none of its 53,763 GGA sentences has a fix, and the radio's ZDA clock runs
  1 h 35 min 34 s ahead of the base stations (2007-04-09 is a different station's rollover). With the GPS antenna locked,
  expect real positions and either a correct date or a rollover date that v0.4 corrects.

---

## 4. Parts list
* ESP32-2432S028R (CYD) and its PicoBlade 4-pin cable
* RS-232↔TTL adapter, **MAX3232** (3.3 V capable), with DB9
* microSD card, 4–32 GB, FAT32 (bigger cards should be exFAT, which SdFat handles)
* 12 V→5 V USB buck (≥1 A) or car USB charger, plus a micro-USB cable
* Optional: small 8 Ω speaker on P4, and a null-modem or gender-changer DB9
* Optional: enclosure (there are many 3D-printable CYD cases)

## 5. Next steps / ideas
* Bench test: feed NMEA from AIS Survey or a PC COM port through the adapter at 115200 and 38400.
* Confirm the radio outputs ZDA or RMC on the same port (for time and position).
  If not, add a cheap GPS module on IO35 (second UART) later.
* Field-test v0.6: check the serial `heap` line with MAP and PET open, and open a GPX track in a viewer.
* Optional: auto-baud detect, screen dimming from the LDR (IO34), HTTPS or a stronger web login.

## Sources
* CYD pinout and connectors: https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display/blob/main/PINS.md
* CYD two-USB variant (inverted colors, USB-C CC issue): https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display/blob/main/cyd.md
* MAX3232 3.0–5.5 V operation: https://www.ti.com/product/MAX3232

## Screen mockups
`mockups/*.png` (on the build box, not needed to build) were rendered by compiling `ui.cpp`, `ui_run.cpp`, `ui_wifi.cpp`
and `stats.cpp` for a PC with LovyanGFX's sprite renderer, then feeding stats from the 11/23 log. They're the real layout,
but the Wi-Fi networks and file list in them are made up.
v0.5 adds `pet_01_egg.png` … `pet_12_seadragon_happy.png`, `pet_contact_sheet.png`, and two animations
(`anim_deckhand_eating.gif`, `anim_seadragon_happy.gif`). `mock_app <log> x <dir> petsim` runs the pet through a whole log.
v0.6 adds `v06_01_dash_spot_hint.png` … `v06_18_guess_reveal.png` and `v06_contact_sheet.png` (`mock_app <drive log> - <dir> v06`).
They're from a **synthetic drive**: the real 11/23 AIS lines with the radio's GGA position moved along a made-up route
(Astoria → South Jetty → Seaside → Ecola → Astoria Column), so ranges in them aren't real survey results.
`host_tests/v06/run_v06.sh` runs the same drive (or the real log) through the survey/PING code with a fake SD card and NVS,
including a power cut in the middle of a GPX write, and checks the GPX files against the GPX 1.1 schema.
