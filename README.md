# MobileAIS_CYD

**A mobile AIS site-survey logger for the ESP32-2432S028R "Cheap Yellow Display" (CYD).**
It reads an AIS radio's RS-232 NMEA stream, writes every raw line to a microSD card, and shows a live touchscreen dashboard. It also serves a web page over Wi-Fi, and it has a pet named **PING** that lives on your AIS data.

**Firmware version: v0.7.3** (Arduino sketch in [`MobileAIS_CYD/`](MobileAIS_CYD/))

> Logging always comes first. The UART is read between every UI, Wi-Fi and SD step, and slow jobs back off when the radio backlog builds up.

## Screenshots

| | |
|---|---|
| ![PING and its stages on the board](docs/screenshots/pet_contact_sheet.svg) | ![v0.6 map, spots, badges, diary and games on the board](docs/screenshots/v06_contact_sheet.svg) |
| PING's life stages and moods (rendered from the real UI code) | MAP, SPOTS, badges, diary and games (rendered from the UI code with a synthetic drive) |

| | | |
|---|---|---|
| ![Coverage heat map](docs/screenshots/v06_04_map_heat.svg) | ![PING with explorer hat](docs/screenshots/v06_09_pet_explorer_hat.svg) | ![Games menu](docs/screenshots/v06_14_games_menu.svg) |
| Coverage heat map | PING with an outfit | Games menu |

Web page (`/ping`):

| | |
|---|---|
| ![PING web page, CATCH start](docs/screenshots/web_ping_live_board.svg) | ![CATCH mid-game](docs/screenshots/web_catch_playing.svg) |
| PING and the CATCH start screen | CATCH mid-game |
| ![NEAREST? game](docs/screenshots/web_nearest.svg) | ![Outfit picker](docs/screenshots/web_outfits.svg) |
| NEAREST? game | Outfit picker |

The board-screen images are rendered on a PC from this firmware's own UI code, fed with logged data. The Wi-Fi names and file lists in them are made up, and the map and ship names come from a synthetic drive. They show the real layout, not real survey results. (The images are stored as SVG files wrapping a PNG, so they render in the README.)

## Hardware

* **ESP32-2432S028R "CYD"** (two-USB version, ILI9341 panel by default) and its 4-pin PicoBlade cable
* **RS-232 to TTL adapter, MAX3232** (3.3 V capable), with DB9. **Never connect radio RS-232 straight to the CYD.**
* microSD card, 4 to 32 GB FAT32 (bigger cards should be exFAT)
* 12 V to 5 V USB buck (at least 1 A) or a car USB charger, plus a micro-USB cable
* Optional: small 8 Ω speaker on P4, enclosure

Wiring on connector **CN1**: GND to adapter GND, **IO27 (UART2 RX) to adapter TXD**, 3.3V to adapter VCC, IO22 (TX) to adapter RXD (optional). Don't use P1 (UART0, wired to the USB-serial chip) or IO21 (backlight). Default radio baud is 115200 (changeable on the SETTINGS page). Full wiring notes and power tips are in [docs/DEVELOPER_NOTES.md](docs/DEVELOPER_NOTES.md).

## Features

* **Raw logging to microSD**: checksum-checked NMEA lines, one `ais_YYYYMMDD.txt` file per Pacific-time day, with a session header. Bad lines are counted and dropped.
* **Clock from the radio**: `$..ZDA`/`$..RMC`, GPS week-rollover correction, and a fallback to AIS base-station time when there's no GPS fix.
* **Touchscreen dashboard**: DASH (live counters, channel A/B, 30-minute chart), RUN (current-run stats and message types), SHIPS (vessel table and detail), LOGS (past runs, summaries, raw view), MORE (live NMEA, Wi-Fi, PET, MAP, SPOTS, SETTINGS).
* **Coverage MAP and best-spot finder**: cover/heat/track views, MARK saves per-spot stats, GPX tracks on the SD card.
* **Wi-Fi and web page**: join a network from the touchscreen keyboard or the web page, saved networks, mDNS (`mobileais.local`), and a fallback access point with a random per-board password and a captive portal. Optional HTTP Basic login (user `admin`), off until a password is set on the SETTINGS page.
* **AIS server forwarder** (v0.7) and screen-freeze fixes.
* **No credentials in source.** Wi-Fi passwords and the web login are entered on the device and stored in the ESP32's NVS flash. (NVS is not encrypted by default, so anyone with the board and a USB cable can read them.)

### PING, the AIS pet

**MORE > PET** shows a small Tamagotchi-style creature named **PING** that feeds on your radio data.

* **Stats**: FOOD (packets feed it), JOY (new vessels, range records), ENERGY (it naps and sleeps when the radio is quiet), XP and level.
* **Evolution** by lifetime packets and unique vessels met: Egg, Hatchling, Buoy Pup, Deckhand, Captain, Sea Dragon.
* **Moods**: content, happy, eating, excited, WHOA (range record), hungry, bored, sleepy, asleep, sick (many bad checksums), grumpy (no SD card), and more.
* **v0.6+**: 22 badges, a travel diary, outfits that unlock by badge or level, and mini-games (CATCH the packets, NEAREST ship?).
* **v0.7.1**: PING's progress survives power loss (A/B NVS slots with a CRC, periodic XP saves, an SD mirror).
* **v0.7.3**: PING on the web page (`http://<board IP>/ping`) with the same art and browser games. The board keeps the game answers and timing itself (anti-cheat).

## Build and flash

Needs the Arduino IDE 2 (or `arduino-cli`) with:

* **ESP32 core** (tested with 3.3.10)
* Libraries: **LovyanGFX** (tested with 1.3.0) and **SdFat** (tested with 2.3.0)

1. Open `MobileAIS_CYD/MobileAIS_CYD.ino`. The folder name must match the sketch name, so don't rename it.
2. Board: **ESP32 Dev Module**. Upload speed 921600 (use 460800 if it fails). Flash size 4 MB. **Partition Scheme: Huge APP (3MB No OTA/1MB SPIFFS)**, which is required since v0.3. PSRAM: disabled.
3. Panel: `config.h` has `CYD_PANEL_ST7789`. It's `0` for an ILI9341 panel. If a different CYD shows inverted colors (red looks cyan), set it to `1`.
4. Pick the CH340 serial port and upload. If it can't connect, hold **BOOT**, tap **RST**, and release BOOT once "Connecting..." shows.

Command line:

```
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app MobileAIS_CYD
arduino-cli upload  --fqbn esp32:esp32:esp32:PartitionScheme=huge_app -p <port> MobileAIS_CYD
```

First boot runs touch calibration: tap the arrow tips. To redo it, hold **BOOT** while powering on, or use MORE > SETTINGS > CAL TOUCH. The serial monitor at 115200 prints a status line every 15 s.

## Regenerating the web pages in flash

The dashboard and PING page live in `MobileAIS_CYD/web/index.html` and `MobileAIS_CYD/web/ping.html`. After you edit either file, rebuild the gzipped arrays that the firmware serves:

```
python3 tools/gen_web_assets.py
```

Run that from the repository root. The script reads those two HTML files and overwrites `MobileAIS_CYD/web_assets.h`. Don't edit `web_assets.h` by hand. Python 3 is enough; no extra packages are needed.

## Repository layout

```
MobileAIS_CYD/     Arduino sketch (firmware v0.7.3) and web page sources
tools/             gen_web_assets.py (rebuilds MobileAIS_CYD/web_assets.h)
docs/              developer notes (full original README) and screenshots
LICENSE            MIT
```

## License

[MIT](LICENSE), Copyright (c) 2026 Markus Peterson.
