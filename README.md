# XIAO ESP32-S3 Research Multi-Tool

A self-contained, Wi-Fi-served research bench for **Sub-GHz RF, Infrared, and NFC/RFID** — plus wireless scanners, on-device apps, and networked chess — built on a **Seeed XIAO ESP32-S3** and the XIAO Expansion Board.

It boots its own Wi-Fi access point and serves a single-page dashboard over a live WebSocket. **No cloud, no companion app, no internet connection required** — everything runs on the device and in your browser.

> Built for **educational, research, and authorized-lab use**, on hardware you own or are explicitly permitted to test.

---

## Contents

- [Features](#features)
- [Hardware](#hardware)
- [Wiring](#wiring)
- [IR LED transmit driver](#ir-led-transmit-driver)
- [Libraries](#libraries)
- [Build &amp; flash](#build--flash)
- [Usage notes](#usage-notes)
- [Capabilities &amp; honest limits](#capabilities--honest-limits)
- [Safety &amp; legal](#safety--legal)
- [Architecture](#architecture)
- [Troubleshooting](#troubleshooting)
- [Project structure](#project-structure)
- [License](#license)

---

## Features

| Module | Capabilities |
|---|---|
| **Dashboard** | Live temperature / pressure / altitude, Sub-GHz RSSI, uptime, free heap, and per-subsystem up/down status. |
| **Infrared** | Receive + decode (protocol / value / bits). Transmit: decoded replay, raw-timing replay, and full air-conditioner state frames. Manual send with a **preset code library** (NEC remote kit, LG / Samsung / Sony TVs) and a **repeat count**. **Capture-to-preset**: save real-remote captures as named codes in your browser. |
| **NFC / RFID** | Always-armed IRQ reader (UID + coarse type on tap). **NDEF Type-4 tag emulation** (a phone tapped to the antenna reads a URL). **Tag writing**: NTAG/Ultralight pages and Mifare Classic blocks (factory default key). |
| **Sub-GHz** | Live RSSI, RSSI sweep, and a **frequency analyzer** across common ISM channels. Live-configurable **frequency / modulation / data-rate / bandwidth / TX power**. **Fixed-code** (RCSwitch) capture + replay and **raw OOK** envelope capture + replay — both **carrier-sensed**. 8-slot saved-code bank, manual fixed-code send, repeat count. |
| **Wireless** | Passive **WiFi scanner** (SSID / RSSI / channel / encryption / BSSID) and passive **BLE scanner** (address / name / RSSI). Scanning only — no deauth, capture, or attacks. |
| **Apps** | **Snake** rendered on the OLED and controlled from a web d-pad (or arrow keys), and a **real-time clock** driven by the onboard PCF8563 RTC (read + set). |
| **Chess** | Two-player **chess** — play a friend on **two phones** over the network (random colors, synced through the device) or **pass-and-play** on one. Plus a **Chess-vs-Checkers** hybrid (one side plays chess, the other checkers, same board; pass-and-play). All rules run in the browser; the device only relays moves. |
| **System** | I²C bus scan, connected-client count, heap / PSRAM. |

---

## Hardware

| Part | Interface | Notes |
|---|---|---|
| Seeed **XIAO ESP32-S3** + XIAO Expansion Board | — | Onboard SSD1306 OLED (`0x3C`) and PCF8563 RTC (`0x51`) |
| **CC1101** 433 MHz transceiver | SPI | SMA antenna |
| **PN532** NFC/RFID module | I²C | DIP switches set to I²C: **SW1 = ON, SW2 = OFF** |
| **HX1838** IR receiver | digital | Receive side |
| **IR LED** (940 nm) + **2N3904** driver | GPIO | Transmit side — see driver schematic below |
| **BMP280** temp/pressure sensor | I²C | Environment telemetry |

> The XIAO ESP32-S3 **Sense** camera daughterboard was removed; the microSD that shared the CC1101 SPI bus went with it.

---

## Wiring

Pin map (XIAO board label → ESP32-S3 GPIO). **Note the label and GPIO number differ** — e.g. board label `D2` is `GPIO3`.

| Signal | Label | GPIO |
|---|---|---|
| I²C SDA | D4 | 5 |
| I²C SCL | D5 | 6 |
| PN532 IRQ | D1 | 2 |
| IR receive (HX1838) | D7 | 44 |
| IR transmit (driver) | D6 | 43 |
| CC1101 SCK | D8 | 7 |
| CC1101 MISO | D9 | 8 |
| CC1101 MOSI | D10 | 9 |
| CC1101 CSN | D2 | 3 |
| CC1101 GDO0 | D0 | 1 |
| CC1101 GDO2 | — | not connected |

**I²C devices** (verify with the System-tab bus scan): OLED `0x3C`, RTC `0x51`, PN532 `0x24`, BMP280 `0x76` or `0x77`.

**CC1101 notes:** SCK/MISO/MOSI are plain point-to-point wires (no resistors). CSN takes an optional pull-up (a ~2 kΩ to 10 kΩ to 3V3 keeps it deselected during boot). GDO2 is unused and left floating.

### IR LED transmit driver

A low-side NPN switch. GPIO43 idles high at boot (it is UART0-TX), so the firmware drives it low as the first action in `setup()` to minimise the boot-time LED flash.

```
                3V3   (use 5V for ~40% more range, see below)
                 │
               [ 22 Ω ]          series / current-limit
                 │
              IR LED  (anode = long leg to 22 Ω, cathode = short leg down)
                 │
                 C
 D6/GPIO43 ──[ 470 Ω ]── B   2N3904 (NPN)
                 │        E
             [ 10 kΩ ]    │
                 │        │
                GND ──────┴──── GND
```

Values shown are for a 3.3 V rail with a low-power 940 nm LED (~75 mA pulsed). **For more range, move the LED anode to the 5 V pin** (keep the 22 Ω): that raises the pulsed current to ~155 mA — still under the 2N3904's 200 mA ceiling since IR is low-duty — for roughly √2 ≈ **40% more range**. A narrow-beam blaster LED (e.g. TSAL6200) gains more than the rail change alone.

---

## Libraries

Install via the Arduino **Library Manager** unless noted:

- **ESP Async WebServer** — by **ESP32Async** *(see the fork note below)*
- **Async TCP** — by **ESP32Async** *(must match the web server fork)*
- **Adafruit BMP280**, **Adafruit PN532**, **Adafruit SSD1306** (+ **Adafruit GFX**)
- **IRremoteESP8266** (≥ 2.8.6)
- **SmartRC-CC1101-Driver-Lib** by **LSatan**
- **RCSwitch** ("rc-switch")
- **BLE** uses the ESP32 core's built-in BLE library — no extra install. Set `#define ENABLE_BLE 0` near the top of the sketch to compile it out if Wi-Fi + BLE coexistence is unstable or the sketch won't fit.

> **AsyncTCP / ESPAsyncWebServer fork matters.** Use the **ESP32Async** versions of *both* on arduino-esp32 v3.x. The older `me-no-dev` ESPAsyncWebServer fails to compile against the newer core with errors like `'mbedtls_md5_starts_ret' was not declared in this scope` (mbedtls renamed those functions). If you hit that: close the IDE, delete any `ESPAsyncWebServer` **and** `AsyncTCP` folders from your Arduino `libraries/` directory, then install only the **ESP32Async** pair (`github.com/ESP32Async/ESPAsyncWebServer` and `.../AsyncTCP`). Mismatched forks are the #1 cause of `multiple definition` / linker errors with this stack.

---

## Build & flash

1. **Arduino IDE** with the ESP32 core (**arduino-esp32 v3.x**).
2. Install the [libraries](#libraries) above.
3. Put **`multitool_web.ino`** and **`web_ui.h`** in the same sketch folder named `multitool_web/`.
4. Board: **XIAO_ESP32S3**. Set **Tools → USB CDC On Boot: Enabled** (so the Serial Monitor works over USB while GPIO43 is used for IR).
5. Flash. On the Serial Monitor (115200 baud) each subsystem reports `OK` and the AP line prints.

### Connecting

Join Wi-Fi **`XIAO-Multitool`** (password `research123`) and browse to **`http://192.168.4.1/`**. The header shows **live** (green) when the WebSocket is connected. The radio runs in **AP+STA** mode so the WiFi scanner works while the access point stays up.

> **Change `AP_SSID` / `AP_PASS`** at the top of the sketch before any real use.

---

## Usage notes

- **Infrared** — Fire a remote at the HX1838 to decode it, then **Replay last**, or use **Send manually** with a preset (or a hex value + bit length). The **Repeat** box adds protocol repeat frames — raise it (2–4) for stubborn air-conditioners. Save any decoded capture as a named preset for later. Aim the LED close and straight at the target's IR window; range depends on LED optical power.
- **NFC** — Run the I²C scan first to confirm the PN532 at `0x24`. Writing: place the card, pick Mifare Classic, and use a **data block (e.g. block 4)** — never block 0 (locked UID) or a sector trailer (blocks 3, 7, 11, …, which hold keys). Emulation is read most reliably by **Android** phones.
- **Sub-GHz** — Set frequency/modulation first (**Apply config**), then use the analyzer, sweep, or capture. Captures are carrier-sensed, so the radio only listens hard when a real signal is present. Everything transmits **only** into gear you own or are authorized to test.
- **Chess** — For two phones: both open the Chess tab, one taps **New 2-phone game**, and White/Black are assigned at random. Or tap **Pass & play** for one-device hotseat. The Chess-vs-Checkers hybrid is pass-and-play only.

---

## Capabilities & honest limits

This tool covers three of a Flipper Zero's five radios and exposes *more* configuration depth on the Sub-GHz side — but some things are not possible on this hardware, and some are not possible for anyone:

**Works here:** Infrared (RX + TX), Sub-GHz configuration / analyzer / fixed-code + raw capture + replay, HF NFC read / write / NDEF emulation, passive WiFi/BLE scanning.

**Passive scanning only:** the WiFi and BLE scanners list what's broadcasting nearby — the same information any phone shows. There is deliberately **no deauth, beacon spam, evil-portal, or handshake/packet capture**: those are indiscriminate and/or exist to enable attacks, so they are out of scope for this project.

**Not possible on this hardware:**
- **125 kHz LF RFID** (EM4100, HID Prox, hotel cards) — the PN532 is 13.56 MHz only; LF needs different silicon and antenna.
- **iButton / 1-Wire** (Dallas keys) — no probe hardware wired.
- **Full Mifare Classic cracking / arbitrary UID emulation** — beyond the PN532's practical ability.

**Not possible for anyone (cryptography, not effort):**
- **Rolling-code / encrypted replay** — modern car fobs, garage openers, and any AES/KeeLoq device change their code every press; a captured code is useless on replay. A Flipper cannot clone these either.

---

## Safety & legal

- **Transmit only on license-free ISM bands, into devices you own or are explicitly authorized to test.** RF transmission is regulated (e.g. FCC Part 15 in the US); do not transmit on licensed bands or jam.
- NFC writing to sector trailers can permanently lock a card sector — stick to data blocks.
- This project is for learning how these systems work. Use it lawfully and responsibly.

---

## Architecture

- **Single-file web UI** (`web_ui.h`) served from PROGMEM — no external fonts, CDNs, or scripts, since the device is an offline access point.
- **WebSocket callbacks** run in the AsyncTCP task and only set volatile request flags or small structs. **All I²C/SPI happens in `loop()` workers**, so radio/bus operations never run inside a network callback.
- **Non-blocking by default** — no `delay()` outside init. The RSSI sweep, frequency analyzer, and WiFi scan are non-blocking; the only brief blocking is on-demand TX bursts, the BLE scan (~3 s), and the NFC emulation session (which pumps `ws.cleanupClients()` so sockets stay alive).
- **Carrier-sensed capture** — Sub-GHz capture arms the radio and watches RSSI, attaching the edge/RCSwitch interrupt **only once a real signal appears**. This prevents the ambient-noise interrupt storm that would otherwise modulate the 3.3 V rail into audible static.
- **Chess/checkers** rules run entirely in the browser; the device is a thin move-relay, so game load on the MCU is negligible.

---

## Troubleshooting

| Symptom | Likely cause / fix |
|---|---|
| `mbedtls_md5_*_ret was not declared` at compile | Wrong AsyncWebServer fork — use the **ESP32Async** AsyncTCP + ESPAsyncWebServer pair; delete `me-no-dev` copies from `libraries/`. See [Libraries](#libraries). |
| A subsystem shows down on the dashboard | Check wiring; run the **I²C scan**. PN532 missing → confirm DIP switches (SW1 ON / SW2 OFF) and I²C wiring. |
| No AP to join | Confirm the sketch flashed and the Serial Monitor shows the AP line; don't set Wi-Fi TX power too low. |
| IR replay does nothing | Aim close and straight; confirm the LED emits via a phone **front** camera; verify the signal wire is on **D6/GPIO43**. Range is limited by LED optical power (see driver notes). |
| Air-conditioner ignores replay | Raise the IR **Repeat** count; get close to the unit's IR window. |
| Sub-GHz makes a static/whine | The carrier-sense threshold (`RAW_RSSI_THRESH`, default −78 dBm) is below your local noise floor — lower it. |
| Device unstable after adding BLE | Set `#define ENABLE_BLE 0` and reflash; Wi-Fi + BLE share one radio. |
| Serial Monitor is blank | Set **USB CDC On Boot: Enabled** and select the correct port. |

---

## Project structure

```
multitool_web/
├── multitool_web.ino   # firmware: peripherals, web server, WebSocket, workers
└── web_ui.h            # the entire dashboard (HTML/CSS/JS) served from PROGMEM
README.md               # this file
```

Only the two files in `multitool_web/` are needed to build. `web_ui.h` is included by the sketch and served to the browser.

---

## License

No license is applied yet. If you want others to reuse this, add one — e.g. drop an [MIT](https://choosealicense.com/licenses/mit/) `LICENSE` file in the repo root. Note that the third-party Arduino libraries listed above keep their own licenses.

---

*A hardware-and-firmware learning project. Contributions and issues welcome.*
