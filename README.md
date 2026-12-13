# IR Trigger: Interactive Touchpoints for Light-Up IR Merchandise

Guests buy light-up toys that send an IR signal. Point one at an activation in the park, and it reacts: lights, a prop moves, an effect plays.

IR Trigger is the receiving end of that interaction. The ESP32 IR reciever watches for the toy's IR signal and closes a relay (a contact closure) that can start almost anything: a show controller, a prop, or an audio player. A NeoPixel LED ring on the box shows guests where to aim, and it plays an effect when they hit it.

The goal is to make these touchpoints **cheap, easy and fast to deploy**:

- **Cheap:** off-the-shelf parts (an ESP32-WROOM-32E or ESP32-S3-WROOM-1 board, an IR receiver, a relay module, a NeoPixel ring, and a DS3231 clock).
- **Easy:** no app, no network, and no laptop needed in the field. Everything is set up from a phone over the ESP's own Wi-Fi.
- **Fast:** flash a unit from a web browser, give it a name, wire up the contact closure, and it's ready.

This is a vibe-coded project, built in conversation with Claude. The firmware and web flasher were generated with Claude and refined through testing on real hardware. Review the code before relying on it, especially for anything safety-critical, and use it at your own risk.

---

## How it works

1. Between triggers, the LED ring plays an idle effect that draws guests in and shows where to aim.
2. When a toy's IR code arrives and matches the current season mode, the relay closes for the set hold time, and the ring plays a **trigger effect**.
3. Until the hold time is over, any IR trigger is ignored, so one guest can't spam the effect.
4. Every trigger is counted, so you can see how much each touchpoint is used.

---

## Seasonal modes

Each holiday season's merchandise sends its own IR address, so one touchpoint can be set to respond only to the current season's toys.

| Mode           | Responds to            | Default look                                               |
|----------------|------------------------|------------------------------------------------------------|
| **Any**        | Every valid IR code    | Your own colors and effects                                |
| **Haunt**      | Address `0x424B` only  | Red candle-flicker idle; orange and purple chase on trigger |
| **Winterfest** | Address `0x0000` only  | Blue snow-sparkle idle; red and white chase on trigger      |

Switching to Haunt or Winterfest loads that season's preset colors and effects. You can still change any of them on the settings page afterwards. The presets are `PRESET_HAUNT` and `PRESET_WINTER` in `src/main.cpp`.

The season count starts over when you switch between Haunt and Winterfest, so each season's usage is tracked separately.

---

## Hardware

### Parts

| Part                                | Purpose                                              |
|-------------------------------------|------------------------------------------------------|
| ESP32-WROOM-32E or ESP32-S3-WROOM-1 dev board | The controller; runs the Wi-Fi and the settings page |
| IR receiver module                  | Picks up the toy's IR signal                         |
| Relay module                        | The contact closure output                           |
| 24-pixel NeoPixel ring (WS2812)    | Idle glow and trigger effects                        |
| DS3231 real-time clock + coin cell  | Keeps time through power loss                        |
| ~330 Ω resistor                     | In series with the ring's data line                  |

### Wiring

```
                           ESP32-WROOM-32E
                       ┌─────────────────────┐
  IR receiver          │                     │          Relay module
    OUT ──────────────▶│ GPIO 27     GPIO 26│─────────▶ IN
    VCC ───────────────│ 3V3              5V │────────── VCC
    GND ───────────────│ GND             GND │────────── GND
                       │                     │           COM / NO ──▶ show control,
  DS3231 RTC           │                     │                        prop or effect input
    SDA ◀─────────────▶│ GPIO 21            │
    SCL ◀──────────────│ GPIO 22             │          NeoPixel ring (24 WS2812)
    VCC ───────────────│ 3V3         GPIO 25 │──[330Ω]─▶ DIN
    GND ───────────────│ GND              5V │────────── 5V
                       │                 GND │────────── GND
                       └─────────────────────┘
```

The diagram shows the ESP32-WROOM-32E. The ESP32-S3-WROOM-1 uses different pins, because GPIO 22-25 don't exist on the S3 and GPIO 26-32 are used by its flash:

| Connects to                        | ESP32-WROOM-32E | ESP32-S3-WROOM-1 | Set in code as |
|------------------------------------|-----------------|------------------|----------------|
| IR receiver OUT                    | GPIO 27         | GPIO 4           | `IR_PIN`       |
| Relay module IN                    | GPIO 26         | GPIO 5           | `RELAY_PIN`    |
| NeoPixel ring DIN (through ~330 Ω) | GPIO 25         | GPIO 6           | `LED_PIN`      |
| DS3231 SDA                         | GPIO 21         | GPIO 8           | `SDA_PIN`      |
| DS3231 SCL                         | GPIO 22         | GPIO 9           | `SCL_PIN`      |

The firmware picks the right set of pins for the board it's built for.

Notes:
- The power pins shown are typical. Check the voltage your specific modules need. All grounds must be connected together.
- The relay's contacts are a dry closure. Wire COM and NO (normally open) to whatever the activation needs triggered.
- If your relay module is active-low (it closes when the pin goes LOW), set `RELAY_ACTIVE_HIGH = false` in `src/main.cpp`.
- To use different pins, change the constants in the "Hardware pins" section of `src/main.cpp` (there is one block per board). On the S3, avoid GPIO 0, 3, 45 and 46 (boot straps), 19/20 (USB), 26-37 (flash and PSRAM) and 43/44 (serial).
- Without the DS3231, the box still works on the ESP32's internal clock, but you'll have to set the time after every power-up.

### Libraries

| Library                     | Used for                     |
|-----------------------------|------------------------------|
| **RTClib** (Adafruit)       | DS3231 clock                 |
| **IRremote**                | Decoding IR codes            |
| **Adafruit NeoPixel**       | Driving the LED ring         |
| WiFi, WebServer, DNSServer  | Wi-Fi network, settings page, captive portal (included with the ESP32 Arduino core) |
| Preferences                 | Saving settings in flash     |
| Update                      | Wireless firmware updates    |

The first three come from the Arduino Library Manager or PlatformIO. The rest come with the ESP32 Arduino core.

---

## Deploying a touchpoint

1. Flash it. Open the web flasher in Chrome or Edge at this link https://dgreen1131.github.io/ESP32-IR-Triggered-Relay/, plug in the ESP32 or ESP32-S3 over USB (the board type is detected automatically), and enter a device name (e.g. the activation's name). That name becomes the Target's Wi-Fi network name, so several units can sit side by side without confusion.
2. Join its Wi-Fi. On a phone, connect to the network with the device name (default `IR-Trigger`). The default password is set by `DEFAULT_PASS` in `src/main.cpp` and can be changed after connecting.
3. Open the settings page. It should pop up on its own. If not, go to http://192.168.4.1/.
4. Set it up:
   - Set the date and time ("Use this device's time" fills it from your phone).
   - Choose the season mode.
   - Adjust the hold time, colors, effects and brightness to suit the activation.
   - Optionally, set the weekly schedule to match park hours.
   - **Change the Wi-Fi password.**
5. Test it. Press Test trigger, then try a real toy. "Last used" shows each IR code received and whether it triggered or was ignored.
6. Back it up. Download a settings backup and load it onto the next unit to copy the same setup quickly.

---

## Settings page

| Section            | What it's for                                                                            |
|--------------------|------------------------------------------------------------------------------------------|
| Statistics         | All-time, season and today's counts; the last IR code seen; a 30-day chart; CSV download |
| Relay              | Hold time (50–60000 ms). This is also the lockout and the trigger effect length.         |
| LEDs               | Idle color, trigger colors 1 and 2, idle and trigger effects, speed, brightness          |
| IR Mode            | Any, Haunt or Winterfest                                                                 |
| Schedule           | On/off hours for each day; days can be turned off. Outside the hours, the ring is dark and IR is ignored. |
| Wi-Fi              | Change the network password                                                              |
| Date and time      | Set the clock                                                                            |
| Backup and restore | Save settings to a file or load them from one                                            |
| Firmware update    | Install new firmware from the device's webpage                                           |

Light effects
- Idle: Pulse, Candle flicker, Snow sparkle, Solid glow
- Trigger: Chase, Comet, Lightning, Sparkle

---

## Updating firmware

- Wireless (preferred in the field): on the settings page, go to Firmware update and upload `firmware.bin` for that board. Use the app image, which is published on the flasher site at `firmware/esp32/firmware.bin` (ESP32-WROOM-32E) and `firmware/esp32s3/firmware.bin` (ESP32-S3-WROOM-1), not a merged or factory file. The settings page shows which board a unit is, and it refuses a file built for the other chip. This needs the two-slot partition layout, so each unit must be flashed over USB with the web flasher once first.
- USB: run the web flasher again with "Erase device" unchecked.

Either way, saved settings, the password and the counts are kept. Flashing with "Erase device" checked resets everything, including the password, to factory defaults.

---

## Troubleshooting

| What you see                                   | Likely cause                                                    |
|------------------------------------------------|-----------------------------------------------------------------|
| Ring is dark and IR does nothing               | It's outside the schedule (the settings page says so)           |
| "Last used" shows a code marked *ignored*      | The toy's address doesn't match the current season mode         |
| Some triggers are missed during an effect      | The hold time lockout is still running                          |
| "DS3231 lost power" on the settings page       | Replace the coin cell and set the clock                         |
| "DS3231 not detected"                          | Check the SDA/SCL wiring. Until it's fixed, the clock resets on power loss. |

For more detail, the serial monitor (115200 baud) logs every IR code received and whether it triggered. It also logs the clock status at startup, clock changes, firmware updates, and the network name and settings page address.

---

## Web addresses

The settings page uses these addresses on the device (http://192.168.4.1):

| Address          | Method | What it does                                  |
|------------------|--------|-----------------------------------------------|
| `/`              | GET    | Settings page                                 |
| `/save`          | POST   | Saves the settings form                       |
| `/settime`       | POST   | Sets the clock                                |
| `/test`          | POST   | Fires a test trigger (not counted)            |
| `/status`        | GET    | Live counts, last IR code and device time     |
| `/history.json`  | GET    | Daily counts for the chart                    |
| `/history.csv`   | GET    | Daily counts as a download                    |
| `/backup`        | GET    | Settings backup download (JSON)               |
| `/update`        | POST   | Firmware upload                               |
| anything else    | —      | Redirects to the settings page                |

---

## Code layout

`src/main.cpp` is split into numbered sections, each with a short description at the top:

| #  | Section                         | #  | Section                          |
|----|---------------------------------|----|----------------------------------|
| 1  | Libraries                       | 11 | Clock, schedule and daily rollover |
| 2  | Hardware pins                   | 12 | LED effects: idle                |
| 3  | Configuration you can change    | 13 | LED effects: trigger             |
| 4  | Hardware and server objects     | 14 | Triggering the relay             |
| 5  | Saved settings                  | 15 | Settings web page (HTML/CSS/JS)  |
| 6  | Statistics and history          | 16 | Web request handlers             |
| 7  | Runtime state                   | 17 | Wireless firmware update         |
| 8  | Small helpers                   | 18 | Captive portal                   |
| 9  | Device name (from the web flasher) | 19 | `setup()`                     |
| 10 | Saving and loading (flash)      | 20 | `loop()` and its tasks           |

Most changes you'd make before a build are in **section 3**: the default Wi-Fi name and password, relay polarity, LED count, idle glow levels, the seasonal IR addresses and the seasonal presets.

---

## Building

`pio run` builds both boards: the `esp32dev` env (ESP32-WROOM-32E) and the `esp32s3` env (ESP32-S3-WROOM-1). Use `pio run -e esp32s3` to build just one.

`tools/make_site.sh` builds both and assembles the web flasher in `./site` for local testing. The GitHub Actions workflow does the same on every push to `main` and publishes it to GitHub Pages. Each board's files go in their own folder (`firmware/esp32`, `firmware/esp32s3`), and `web/manifest.json` lists both, so the flasher installs the right one for the connected chip. The ESP32-S3 bootloader goes at offset 0x0; the original ESP32's goes at 0x1000.
