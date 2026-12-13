/*
 * ============================================================================
 *  IR TRIGGER
 *  IR-activated contact closure with a NeoPixel LED ring and a phone setup page
 * ============================================================================
 *
 *  WHAT IT DOES
 *  ------------
 *  An IR receiver listens for codes from a remote or IR emitter. When a code
 *  that matches the current IR mode comes in, the ESP32:
 *
 *    1. Closes the relay (a dry contact closure for show control, a prop
 *       controller, etc.) for the "hold time".
 *    2. Plays a trigger light effect on the 24-pixel NeoPixel ring.
 *    3. Ignores any more IR until the hold time is over (the lockout).
 *    4. Counts the trigger (all-time, this season, today).
 *
 *  Between triggers the ring shows an idle effect. Outside the weekly
 *  schedule (if you use one), the ring stays dark and IR is ignored.
 *
 *  Everything is set up from a phone. The ESP32 runs its own Wi-Fi network
 *  with a sign-in page that opens the settings, so no internet or app is
 *  needed.
 *
 *  FEATURES
 *  --------
 *    - IR modes: Any code, Haunt only (address 0x424B), Winterfest only (0x0000)
 *    - Relay hold time, which also sets the lockout and the trigger effect length
 *    - 4 idle effects and 4 trigger effects, with custom colors and brightness
 *    - Weekly on/off schedule kept by a DS3231 real-time clock
 *    - Trigger counts, a 30-day chart, and up to 90 days of CSV history
 *    - Settings backup and restore (JSON file)
 *    - Wireless firmware update from the settings page
 *
 *  SUPPORTED BOARDS
 *  ----------------
 *  The same file builds for both chips. The pins are picked automatically
 *  from the board you compile for (see section 2):
 *
 *                              ESP32-WROOM-32E   ESP32-S3-WROOM-1
 *    IR receiver OUT        <-     GPIO 27           GPIO 4
 *    Relay module IN         ->    GPIO 26           GPIO 5
 *    NeoPixel ring DIN       ->    GPIO 25           GPIO 6
 *    DS3231 SDA             <->    GPIO 21           GPIO 8
 *    DS3231 SCL              ->    GPIO 22           GPIO 9
 *
 *  Set RELAY_ACTIVE_HIGH to match your relay module, and feed the ring's DIN
 *  through a ~330 ohm resistor.
 *
 *  ESP32-S3 notes: GPIO 22-25 don't exist on the S3, and GPIO 26-32 (plus
 *  33-37 on modules with octal PSRAM) are used by the flash, so the S3 uses
 *  different pins. Avoid GPIO 0, 3, 45, 46 (boot straps), 19/20 (USB) and
 *  43/44 (serial) if you move things around.
 *
 *  LIBRARIES (install from the Arduino Library Manager)
 *  ----------------------------------------------------
 *    - RTClib            (Adafruit)
 *    - IRremote          (uses the IRremote.hpp API)
 *    - Adafruit NeoPixel
 *  WiFi, WebServer, DNSServer, Preferences and Update come with the ESP32
 *  Arduino core.
 *
 *  FIRST-TIME USE
 *  --------------
 *    1. Power the device and join its Wi-Fi network. The network name is the
 *       device name set by the web flasher (default "IR-Trigger"). The
 *       default password is "IRtrigger@1!".
 *    2. The settings page should open by itself. If it doesn't, browse to
 *       http://192.168.4.1/
 *    3. Set the date and time, choose your settings, press Save, and change
 *       the Wi-Fi password.
 *
 *  SERIAL MONITOR (115200 baud) logs every IR code, whether it triggered or
 *  was ignored, plus clock, firmware update and startup messages.
 *
 *  CONTENTS
 *  --------
 *     1. Libraries
 *     2. Hardware pins
 *     3. Configuration you can change
 *     4. Hardware and server objects
 *     5. Saved settings
 *     6. Statistics and history
 *     7. Runtime state
 *     8. Small helpers
 *     9. Device name (from the web flasher)
 *    10. Saving and loading (flash storage)
 *    11. Clock, schedule and daily rollover
 *    12. LED effects: idle
 *    13. LED effects: trigger
 *    14. Triggering the relay
 *    15. Settings web page (HTML, CSS, JavaScript)
 *    16. Web request handlers
 *    17. Wireless firmware update
 *    18. Captive portal
 *    19. setup()
 *    20. loop() and the tasks it runs
 * ============================================================================
 */


// ============================================================================
//  1. LIBRARIES
// ============================================================================
#include <Arduino.h>
#include <WiFi.h>               // Wi-Fi access point
#include <WebServer.h>          // settings page
#include <DNSServer.h>          // captive portal (sends every address to the page)
#include <Preferences.h>        // saves settings in flash
#include <Update.h>             // wireless firmware update
#include <esp_partition.h>      // reads the device name partition
#include <Wire.h>               // I2C for the DS3231
#include <sys/time.h>           // internal clock (fallback if there's no DS3231)
#include <RTClib.h>             // DS3231 real-time clock
#include <IRremote.hpp>         // IR receiver decoding
#include <Adafruit_NeoPixel.h>  // LED ring


// ============================================================================
//  2. HARDWARE PINS
//  Picked automatically from the chip being compiled for. Change these if you
//  wire the board differently.
//
//  FW_CHIP_ID is the chip ID written into every ESP32 firmware image header.
//  The wireless update (section 17) uses it to refuse a firmware.bin built for
//  the other chip, which would otherwise leave the board unable to boot.
// ============================================================================
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  #define BOARD_NAME "ESP32-S3-WROOM-1"
  const uint16_t FW_CHIP_ID = 0x0009;   // ESP32-S3
  const uint8_t IR_PIN    = 4;    // IR receiver OUT
  const uint8_t RELAY_PIN = 5;    // relay / contact closure driver
  const uint8_t LED_PIN   = 6;    // NeoPixel ring DIN (through ~330 ohm resistor)
  const uint8_t SDA_PIN   = 8;    // DS3231 SDA
  const uint8_t SCL_PIN   = 9;    // DS3231 SCL
#elif defined(CONFIG_IDF_TARGET_ESP32)
  #define BOARD_NAME "ESP32-WROOM-32E"
  const uint16_t FW_CHIP_ID = 0x0000;   // original ESP32
  const uint8_t IR_PIN    = 27;   // IR receiver OUT
  const uint8_t RELAY_PIN = 26;   // relay / contact closure driver
  const uint8_t LED_PIN   = 25;   // NeoPixel ring DIN (through ~330 ohm resistor)
  const uint8_t SDA_PIN   = 21;   // DS3231 SDA
  const uint8_t SCL_PIN   = 22;   // DS3231 SCL
#else
  #error "Unsupported chip: build for an ESP32 (WROOM-32E) or ESP32-S3 (WROOM-1) board."
#endif


// ============================================================================
//  3. CONFIGURATION YOU CAN CHANGE
//  Build-time options. Most day-to-day settings are on the web page instead
//  (see section 5).
// ============================================================================

// ---- Wi-Fi access point ----------------------------------------------------
// The network name (SSID) is the device name the web flasher writes into the
// "devcfg" flash partition (see section 9). If it's missing, DEFAULT_SSID is
// used. The password starts as DEFAULT_PASS and can be changed on the page.
const char* DEFAULT_SSID = "IR-Trigger";
const char* DEFAULT_PASS = "IRtrigger@1!";

// The Wi-Fi radio turns off this long after power-up and stays off until the
// device is powered off and on again. The relay, IR, LEDs and schedule keep
// working. Set to 0 to keep Wi-Fi on all the time.
const uint32_t WIFI_OFF_AFTER_MS = 10UL * 60UL * 1000UL;   // 10 minutes

// Firmware version, shown on the settings page. Change it here for each release.
const char* FW_VERSION = "V1.0.0";

// ---- Relay -----------------------------------------------------------------
// true  = relay closes when the pin goes HIGH (most modules)
// false = relay closes when the pin goes LOW  (active-low modules)
const bool RELAY_ACTIVE_HIGH = true;

// ---- LED ring --------------------------------------------------------------
const uint16_t NUM_LEDS = 24;         // pixels in the ring
// The settings slider shows 1-100%, but 100% on the slider is only this much real
// brightness (the slider is scaled), which keeps the current draw down.
const uint8_t  MAX_BRIGHT_PCT = 15;

// Ring type. WS2812 / WS2812B rings have only red, green and blue per pixel
// (color order GRB). SK6812 RGBW rings add a dedicated white LED (order GRBW).
// Set to 1 only if your ring has the extra white LED.
#define RING_HAS_WHITE 0
const uint8_t  SEG_LEN  = 4;          // pixels per color block in the Chase effect

// Idle glow limits (0-255, applied before the overall brightness setting)
const uint8_t  IDLE_MIN       = 2;    // dimmest level
const uint8_t  IDLE_MAX       = 60;   // brightest level
const uint32_t IDLE_PERIOD_MS = 3000; // Pulse effect: one full dim-bright-dim cycle
const uint16_t IDLE_FRAME_MS  = 20;   // Pulse effect: redraw interval

// ---- IR modes --------------------------------------------------------------
// Any        : every valid IR code triggers
// Haunt      : only codes with address HAUNT_ADDR trigger
// Winterfest : only codes with address WINTER_ADDR trigger
enum IrMode : uint8_t { MODE_ANY = 0, MODE_HAUNT = 1, MODE_WINTER = 2 };
const char*    MODE_NAMES[] = { "Any", "Haunt", "Winterfest" };
const uint16_t HAUNT_ADDR   = 0x424B;
const uint16_t WINTER_ADDR  = 0x0000;

// ---- Light effects ---------------------------------------------------------
// The names appear in the drop-downs on the settings page, in this order.
enum IdleFx : uint8_t { IFX_PULSE = 0, IFX_CANDLE = 1, IFX_SPARKLE = 2, IFX_SOLID = 3, IFX_COUNT = 4 };
const char* IDLE_FX_NAMES[] = { "Pulse", "Candle flicker", "Snow sparkle", "Solid glow" };

enum TrigFx : uint8_t { TFX_CHASE = 0, TFX_COMET = 1, TFX_LIGHTNING = 2, TFX_SPARKLE = 3, TFX_COUNT = 4 };
const char* TRIG_FX_NAMES[] = { "Chase", "Comet", "Lightning", "Sparkle" };

// ---- Seasonal presets ------------------------------------------------------
// Loaded when you switch the IR mode to Haunt or Winterfest. Colors are
// 0xRRGGBB. Anything you change by hand in the same save is kept.
struct Preset { uint32_t idle, chase1, chase2; uint8_t idleFx, trigFx; };
const Preset PRESET_HAUNT  = { 0xFF0000, 0xFF6400, 0x9900FF, IFX_CANDLE,  TFX_CHASE };  // red idle; orange + purple
const Preset PRESET_WINTER = { 0x0000FF, 0xFF0000, 0xFFFFFF, IFX_SPARKLE, TFX_CHASE };  // blue idle; red + white


// ============================================================================
//  4. HARDWARE AND SERVER OBJECTS
// ============================================================================
#if RING_HAS_WHITE
Adafruit_NeoPixel ring(NUM_LEDS, LED_PIN, NEO_GRBW + NEO_KHZ800);
#else
Adafruit_NeoPixel ring(NUM_LEDS, LED_PIN, NEO_GRB + NEO_KHZ800);
#endif
WebServer   server(80);
DNSServer   dns;
Preferences prefs;
RTC_DS3231  rtc;


// ============================================================================
//  5. SAVED SETTINGS
//  Everything editable on the settings page. Saved to flash, so it survives
//  power loss and firmware updates. The values here are the factory defaults.
// ============================================================================
struct Settings {
  uint32_t holdMs     = 500;        // relay hold time; also the IR lockout and trigger effect length
  uint32_t idleRGB    = 0xFF0000;   // idle color
  uint32_t chase1RGB  = 0x0000FF;   // trigger color 1
  uint32_t chase2RGB  = 0xFFFFFF;   // trigger color 2
  uint16_t stepMs     = 60;         // trigger effect speed: ms per step (lower = faster)
  uint8_t  brightPct  = 100;        // overall LED brightness, percent
  uint8_t  irMode     = MODE_ANY;
  uint8_t  idleFx     = IFX_PULSE;
  uint8_t  trigFx     = TFX_CHASE;
  bool     schedOn    = false;      // follow the weekly schedule
  uint8_t  dayEn      = 0x7F;       // enabled days: bit 0 = Sunday ... bit 6 = Saturday
  uint16_t dayOn[7]   = { 540, 540, 540, 540, 540, 540, 540 };   // on time,  minutes after midnight (540 = 9:00 AM)
  uint16_t dayOff[7]  = {  60,  60,  60,  60,  60,  60,  60 };   // off time, minutes after midnight (60  = 1:00 AM)
} cfg;

// The Wi-Fi password is saved separately from the other settings.
String apSsid = DEFAULT_SSID;
String apPass = DEFAULT_PASS;
String flashName = "";   // name from the devcfg partition (written by the web flasher), "" if none

// Trigger colors converted to the ring's RGBW format (see applyColors()).
uint32_t chase1 = 0, chase2 = 0;


// ============================================================================
//  6. STATISTICS AND HISTORY
//  Saved to flash. Not included in settings backups.
// ============================================================================
uint32_t allCount    = 0;   // all-time triggers
uint32_t seasonCount = 0;   // triggers since the last switch between Haunt and Winterfest
uint32_t todayCount  = 0;   // triggers today
uint32_t todayKey    = 0;   // the day todayCount belongs to, as yyyymmdd
uint8_t  seasonMode  = 0;   // last seasonal mode used (0 = none yet)

// One record per finished day. Today lives in todayCount until midnight.
// When the list is full, the oldest day is dropped.
struct DayRec { uint32_t key; uint32_t count; };   // key = yyyymmdd
const uint8_t MAX_HIST = 90;
DayRec  hist[MAX_HIST];
uint8_t histN = 0;


// ============================================================================
//  7. RUNTIME STATE
//  Working values that reset at power-up.
// ============================================================================

// ---- Clock and schedule ----
bool     rtcOk = false;          // DS3231 found
bool     rtcLostPower = false;   // DS3231 found but its time was lost (battery)
DateTime cachedNow;              // refreshed once per second
bool     scheduleActive = true;  // false = outside the schedule (LEDs dark, IR ignored)
uint32_t lastTick = 0;

// ---- Relay ----
bool     relayClosed   = false;
uint32_t relayClosedAt = 0;

// ---- LED animation timing ----
uint32_t lastStep      = 0;      // last trigger effect step
uint16_t chaseOffset   = 0;      // position of the Chase / Comet effects
uint32_t lastIdleFrame = 0;      // last idle effect frame
bool     ledsDark      = false;  // ring has been switched off by the schedule

// ---- Per-pixel effect memory ----
uint8_t  fxLvl[NUM_LEDS];        // current brightness of each pixel
uint8_t  fxSel[NUM_LEDS];        // target level (Candle) or color choice (Sparkle)
bool     lgtFlash = false;       // Lightning: currently flashing
uint8_t  lgtCount = 0;           // Lightning: steps left in this flash or gap

// ---- Delayed actions (so the web reply goes out first) ----
bool     rebootPending    = false;   // restart after a firmware update
uint32_t rebootAt         = 0;
bool     wifiOff          = false;   // Wi-Fi radio shut down after WIFI_OFF_AFTER_MS
bool     apRestartPending = false;   // restart Wi-Fi after a password change
uint32_t apRestartAt      = 0;

// ---- Last IR code received (shown as "Last used" on the page) ----
bool     haveLast  = false;
String   lastProto;
uint16_t lastAddr  = 0;
uint16_t lastCmd   = 0;
uint32_t lastMs    = 0;
bool     lastTrig  = false;          // true = it triggered, false = ignored by the IR mode


// ============================================================================
//  8. SMALL HELPERS
// ============================================================================

// Open or close the relay, handling active-high vs active-low modules.
void setRelay(bool on) {
  digitalWrite(RELAY_PIN, (on == RELAY_ACTIVE_HIGH) ? HIGH : LOW);
}

// Convert 0xRRGGBB to the ring's RGBW format, optionally dimmed (scale 0-255).
// On RGBW rings (RING_HAS_WHITE 1) the white shared by R, G and B moves to the white LED, so pure
// white lights only the W channel.
uint32_t toRGBW(uint32_t rgb, uint8_t scale = 255) {
  uint8_t r = (rgb >> 16) & 0xFF;
  uint8_t g = (rgb >> 8) & 0xFF;
  uint8_t b = rgb & 0xFF;
  uint8_t w = 0;
#if RING_HAS_WHITE
  w = r < g ? r : g;
  if (b < w) w = b;
  r -= w; g -= w; b -= w;
#endif
  if (scale != 255) {
    r = (uint16_t)r * scale / 255;
    g = (uint16_t)g * scale / 255;
    b = (uint16_t)b * scale / 255;
    w = (uint16_t)w * scale / 255;
  }
  return Adafruit_NeoPixel::Color(r, g, b, w);
}

// Add two RGBW colors, capping each channel at 255.
uint32_t addColors(uint32_t a, uint32_t b) {
  uint16_t r  = ((a >> 16) & 0xFF) + ((b >> 16) & 0xFF);
  uint16_t g  = ((a >> 8)  & 0xFF) + ((b >> 8)  & 0xFF);
  uint16_t bl = ( a        & 0xFF) + ( b        & 0xFF);
  uint16_t w  = ((a >> 24) & 0xFF) + ((b >> 24) & 0xFF);
  if (r  > 255) r  = 255;
  if (g  > 255) g  = 255;
  if (bl > 255) bl = 255;
  if (w  > 255) w  = 255;
  return Adafruit_NeoPixel::Color(r, g, bl, w);
}

// Set every pixel to one color and show it.
void fillRing(uint32_t c) {
  for (uint16_t i = 0; i < NUM_LEDS; i++) ring.setPixelColor(i, c);
  ring.show();
}

// Refresh the cached RGBW trigger colors after a settings change.
void applyColors() {
  chase1 = toRGBW(cfg.chase1RGB);
  chase2 = toRGBW(cfg.chase2RGB);
}

// Clear the per-pixel effect memory so the next effect starts fresh.
void resetFx() {
  memset(fxLvl, 0, sizeof(fxLvl));
  memset(fxSel, (IDLE_MIN + IDLE_MAX) / 2, sizeof(fxSel));
  lgtFlash = false;
  lgtCount = 0;
}

// Apply the brightness setting (percent) to the ring and redraw right away.
void applyBrightness() {
  // Slider percent -> real brightness, scaled so 100% = MAX_BRIGHT_PCT (never fully off)
  uint32_t level = (uint32_t)cfg.brightPct * MAX_BRIGHT_PCT * 255 / 10000;
  ring.setBrightness((uint8_t)(level < 1 ? 1 : level));
  lastStep = 0;
  lastIdleFrame = 0;
}

// Parse "#RRGGBB" into a number. Returns false if the text isn't a valid color.
bool parseColor(const String &s, uint32_t &out) {
  if (s.length() != 7 || s[0] != '#') return false;
  for (int i = 1; i < 7; i++) if (!isxdigit(s[i])) return false;
  out = strtoul(s.c_str() + 1, nullptr, 16);
  return true;
}

// Format a number as "#RRGGBB".
String colorToHex(uint32_t rgb) {
  char buf[8];
  snprintf(buf, sizeof(buf), "#%06lX", (unsigned long)(rgb & 0xFFFFFF));
  return String(buf);
}

// True if an IR address is allowed to trigger in the current IR mode.
bool irMatches(uint16_t addr) {
  switch (cfg.irMode) {
    case MODE_HAUNT:  return addr == HAUNT_ADDR;
    case MODE_WINTER: return addr == WINTER_ADDR;
    default:          return true;
  }
}

// Join a list of numbers with commas, e.g. "540,540,540".
String joinU16(const uint16_t *a, int n) {
  String s;
  for (int i = 0; i < n; i++) {
    if (i) s += ',';
    s += String((unsigned)a[i]);
  }
  return s;
}

// Build the <option> list for an effect drop-down, marking the selected one.
String fxOptions(const char* const* names, uint8_t n, uint8_t sel) {
  String s;
  for (uint8_t i = 0; i < n; i++) {
    s += "<option value=\"";
    s += String((int)i);
    s += "\"";
    if (i == sel) s += " selected";
    s += ">";
    s += names[i];
    s += "</option>";
  }
  return s;
}

// Read a number from the submitted form and clamp it to lo..hi.
// Returns false if the field wasn't sent.
bool argClamped(const String &name, long lo, long hi, long &out) {
  if (!server.hasArg(name)) return false;
  long v = server.arg(name).toInt();
  out = v < lo ? lo : (v > hi ? hi : v);
  return true;
}

// Read a number from the submitted form only if it is within lo..hi.
// Returns false if the field wasn't sent or is out of range.
bool argInRange(const String &name, long lo, long hi, long &out) {
  if (!server.hasArg(name)) return false;
  long v = server.arg(name).toInt();
  if (v < lo || v > hi) return false;
  out = v;
  return true;
}


// ============================================================================
//  9. DEVICE NAME (FROM THE WEB FLASHER)
//  The web flasher writes a name into a small flash partition called
//  "devcfg". That name becomes the Wi-Fi network name, so several units can
//  run side by side with different names.
//
//  Partition layout:
//    bytes 0-3   "IRCF"   (marker)
//    byte  4     1        (format version)
//    byte  5     length   (1 to 32)
//    bytes 6+    name     (plain printable ASCII)
//  If anything is missing or invalid, DEFAULT_SSID is kept.
// ============================================================================
void loadDeviceName() {
  const esp_partition_t *p = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x99, "devcfg");
  if (!p) return;

  uint8_t buf[40];
  if (esp_partition_read(p, 0, buf, sizeof(buf)) != ESP_OK) return;
  if (buf[0] != 'I' || buf[1] != 'R' || buf[2] != 'C' || buf[3] != 'F' || buf[4] != 1) return;

  uint8_t n = buf[5];
  if (n < 1 || n > 32) return;
  for (uint8_t i = 0; i < n; i++) {
    if (buf[6 + i] < 0x20 || buf[6 + i] > 0x7E) return;
  }

  char name[33];
  memcpy(name, buf + 6, n);
  name[n] = 0;
  apSsid = name;
  flashName = name;
}

// A name is 1 to 32 plain printable characters (this is the Wi-Fi network name).
bool validDeviceName(const String &n) {
  if (n.length() < 1 || n.length() > 32) return false;
  for (unsigned i = 0; i < n.length(); i++) {
    if (n[i] < 0x20 || n[i] > 0x7E) return false;
  }
  return true;
}

// A name changed on the settings page is saved in NVS and wins over the flasher's
// name. It is saved together with the flasher name it replaced ("apbase"), so if
// the device is flashed again with a different name, the new flasher name wins.
void applySavedName() {
  prefs.begin("irtrig", true);
  String nm   = prefs.getString("apname", "");
  String base = prefs.getString("apbase", "");
  prefs.end();
  if (validDeviceName(nm) && base == flashName) apSsid = nm;
}

void saveDeviceName() {
  prefs.begin("irtrig", false);
  prefs.putString("apname", apSsid);
  prefs.putString("apbase", flashName);
  prefs.end();
}


// ============================================================================
//  10. SAVING AND LOADING (FLASH STORAGE)
//  Uses the ESP32 Preferences library, namespace "irtrig".
//
//  Keys:
//    Settings   hold, idle, c1, c2, step, bright, mode, ifx, tfx,
//               sched, dayen, don, doff   (on, off = older single-schedule format)
//    Wi-Fi      appass
//    Stats      all, season, today, tday, smode
//    History    hn (number of days), hist (the day records)
//
//  Key names must stay the same, or saved settings won't load after an update.
// ============================================================================
void loadSettings() {
  prefs.begin("irtrig", false);

  // ---- Settings ----
  cfg.holdMs    = prefs.getUInt("hold", 500);
  cfg.idleRGB   = prefs.getUInt("idle", 0xFF0000);
  cfg.chase1RGB = prefs.getUInt("c1", 0x0000FF);
  cfg.chase2RGB = prefs.getUInt("c2", 0xFFFFFF);
  cfg.stepMs    = prefs.getUShort("step", 60);
  cfg.brightPct = prefs.getUChar("bright", 100);
  if (cfg.brightPct < 1 || cfg.brightPct > 100) cfg.brightPct = 100;
  cfg.irMode    = prefs.getUChar("mode", MODE_ANY);
  cfg.idleFx    = prefs.getUChar("ifx", IFX_PULSE);
  cfg.trigFx    = prefs.getUChar("tfx", TFX_CHASE);
  cfg.schedOn   = prefs.getBool("sched", false);
  cfg.dayEn     = prefs.getUChar("dayen", 0x7F) & 0x7F;

  if (prefs.getBytesLength("don") == sizeof(cfg.dayOn) && prefs.getBytesLength("doff") == sizeof(cfg.dayOff)) {
    prefs.getBytes("don", cfg.dayOn, sizeof(cfg.dayOn));
    prefs.getBytes("doff", cfg.dayOff, sizeof(cfg.dayOff));
  } else {
    // Older firmware saved one on/off pair for every day. Copy it to all 7 days.
    uint16_t on  = prefs.getUShort("on", 9 * 60);
    uint16_t off = prefs.getUShort("off", 1 * 60);
    for (int i = 0; i < 7; i++) { cfg.dayOn[i] = on; cfg.dayOff[i] = off; }
  }

  // ---- Wi-Fi password ----
  apPass = prefs.getString("appass", DEFAULT_PASS);

  // ---- Statistics ----
  allCount    = prefs.getUInt("all", 0);
  seasonCount = prefs.getUInt("season", 0);
  todayCount  = prefs.getUInt("today", 0);
  todayKey    = prefs.getUInt("tday", 0);
  seasonMode  = prefs.getUChar("smode", 0);

  // ---- History ----
  histN = prefs.getUChar("hn", 0);
  if (histN > MAX_HIST) histN = 0;
  if (histN) {
    size_t want = histN * sizeof(DayRec);
    if (prefs.getBytes("hist", hist, want) != want) histN = 0;
  }

  prefs.end();

  // ---- Fix anything out of range (e.g. corrupted or from a different build) ----
  if (cfg.irMode > MODE_WINTER) cfg.irMode = MODE_ANY;
  if (cfg.idleFx >= IFX_COUNT)  cfg.idleFx = IFX_PULSE;
  if (cfg.trigFx >= TFX_COUNT)  cfg.trigFx = TFX_CHASE;
  for (int i = 0; i < 7; i++) {
    if (cfg.dayOn[i]  > 1439) cfg.dayOn[i]  = 540;
    if (cfg.dayOff[i] > 1439) cfg.dayOff[i] = 60;
  }
  if (apPass.length() < 8 || apPass.length() > 63) apPass = DEFAULT_PASS;

  applyColors();
}

void saveSettings() {
  prefs.begin("irtrig", false);
  prefs.putUInt("hold", cfg.holdMs);
  prefs.putUInt("idle", cfg.idleRGB);
  prefs.putUInt("c1", cfg.chase1RGB);
  prefs.putUInt("c2", cfg.chase2RGB);
  prefs.putUShort("step", cfg.stepMs);
  prefs.putUChar("bright", cfg.brightPct);
  prefs.putUChar("mode", cfg.irMode);
  prefs.putUChar("ifx", cfg.idleFx);
  prefs.putUChar("tfx", cfg.trigFx);
  prefs.putBool("sched", cfg.schedOn);
  prefs.putUChar("dayen", cfg.dayEn);
  prefs.putBytes("don", cfg.dayOn, sizeof(cfg.dayOn));
  prefs.putBytes("doff", cfg.dayOff, sizeof(cfg.dayOff));
  prefs.end();
}

void saveApPass() {
  prefs.begin("irtrig", false);
  prefs.putString("appass", apPass);
  prefs.end();
}

void saveStats() {
  prefs.begin("irtrig", false);
  prefs.putUInt("all", allCount);
  prefs.putUInt("season", seasonCount);
  prefs.putUInt("today", todayCount);
  prefs.putUInt("tday", todayKey);
  prefs.putUChar("smode", seasonMode);
  prefs.end();
}

void saveHist() {
  prefs.begin("irtrig", false);
  prefs.putUChar("hn", histN);
  if (histN) prefs.putBytes("hist", hist, histN * sizeof(DayRec));
  prefs.end();
}

// Add a finished day to the history. Days before 2020 (clock never set) and
// days with no triggers are skipped. When full, the oldest day is dropped.
void pushHist(uint32_t key, uint32_t count) {
  if (key < 20200101UL || count == 0) return;
  if (histN && hist[histN - 1].key == key) {
    hist[histN - 1].count += count;          // same day seen again (e.g. clock was changed)
  } else {
    if (histN == MAX_HIST) {
      memmove(hist, hist + 1, (MAX_HIST - 1) * sizeof(DayRec));
      histN--;
    }
    hist[histN].key = key;
    hist[histN].count = count;
    histN++;
  }
  saveHist();
}


// ============================================================================
//  11. CLOCK, SCHEDULE AND DAILY ROLLOVER
//  The DS3231 keeps time through power loss (with its coin cell). Without
//  one, the ESP32's internal clock is used, which resets when power is
//  removed, so the date and time must be set again after every power-up.
// ============================================================================

DateTime getNow() {
  if (rtcOk) return rtc.now();
  return DateTime((uint32_t)time(nullptr));   // internal clock fallback
}

// A date as a single number: yyyymmdd (e.g. 20261031).
uint32_t dayKeyOf(const DateTime &n) {
  return (uint32_t)n.year() * 10000UL + n.month() * 100UL + n.day();
}

// When the date changes, move today's count into the history and start a new day.
void rolloverDay() {
  uint32_t k = dayKeyOf(cachedNow);
  if (k != todayKey) {
    if (todayKey != 0) pushHist(todayKey, todayCount);
    todayKey = k;
    todayCount = 0;
    saveStats();
  }
}

// Is the device inside its scheduled hours right now?
//
// Each enabled day runs from its On time to its Off time:
//   - Off later than On   (9:00 AM -> 5:00 PM): normal window inside the day
//   - Off earlier than On (9:00 AM -> 1:00 AM): runs past midnight into the next day
//   - Off equal to On:                         on all day
// With the schedule turned off, the device is always active.
bool computeActive() {
  if (!cfg.schedOn) return true;

  uint8_t  today     = cachedNow.dayOfTheWeek();   // 0 = Sunday
  uint8_t  yesterday = (today + 6) % 7;
  uint16_t m         = cachedNow.hour() * 60 + cachedNow.minute();

  // Today's own window
  if (cfg.dayEn & (1 << today)) {
    uint16_t on = cfg.dayOn[today], off = cfg.dayOff[today];
    if (on == off) return true;
    if (on < off) { if (m >= on && m < off) return true; }
    else if (m >= on) return true;
  }

  // Yesterday's window carrying on past midnight
  if (cfg.dayEn & (1 << yesterday)) {
    uint16_t on = cfg.dayOn[yesterday], off = cfg.dayOff[yesterday];
    if (on > off && m < off) return true;
  }
  return false;
}

// Called once per second: refresh the time, the schedule and the daily count.
void tickClock() {
  cachedNow = getNow();
  scheduleActive = computeActive();
  rolloverDay();
}

// The current time as "MM/DD/YYYY h:mm:ss AM".
String fmtNow() {
  char b[40];
  int h = cachedNow.hour() % 12;
  if (h == 0) h = 12;
  snprintf(b, sizeof(b), "%02d/%02d/%04d %d:%02d:%02d %s",
           cachedNow.month(), cachedNow.day(), cachedNow.year(),
           h, cachedNow.minute(), cachedNow.second(),
           cachedNow.hour() >= 12 ? "PM" : "AM");
  return String(b);
}


// ============================================================================
//  12. LED EFFECTS: IDLE
//  Shown between triggers, using the idle color.
// ============================================================================

// Pulse: the whole ring slowly breathes between dim and bright.
void drawIdlePulse(uint32_t now) {
  float phase = (now % IDLE_PERIOD_MS) / (float)IDLE_PERIOD_MS;      // 0..1
  float s     = (sinf(phase * 2.0f * PI - HALF_PI) + 1.0f) * 0.5f;   // 0..1, starts dim
  uint8_t level = IDLE_MIN + (uint8_t)((IDLE_MAX - IDLE_MIN) * s * s);
  fillRing(toRGBW(cfg.idleRGB, level));
}

// Candle flicker: each pixel drifts toward a random brightness that changes often.
void drawIdleCandle() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    if (random(100) < 12) fxSel[i] = (uint8_t)random(IDLE_MIN + 6, IDLE_MAX + 1);
    int d = (int)fxSel[i] - (int)fxLvl[i];
    if (d > 0)      fxLvl[i] += (d + 2) / 3;
    else if (d < 0) fxLvl[i] -= (-d + 2) / 3;
    ring.setPixelColor(i, toRGBW(cfg.idleRGB, fxLvl[i]));
  }
  ring.show();
}

// Snow sparkle: a dim glow in the idle color with white twinkles that fade out.
void drawIdleSparkle() {
  const uint8_t base = IDLE_MIN + 8;
  uint32_t baseColor = toRGBW(cfg.idleRGB, base);

  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    fxLvl[i] = fxLvl[i] > 12 ? (uint8_t)(fxLvl[i] * 3 / 4) : 0;   // fade
  }
  if (random(100) < 22) fxLvl[random(NUM_LEDS)] = 255;            // new twinkle

  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    uint8_t white = (uint16_t)fxLvl[i] * 150 / 255;
#if RING_HAS_WHITE
    uint32_t twinkle = Adafruit_NeoPixel::Color(0, 0, 0, white);
#else
    uint32_t twinkle = Adafruit_NeoPixel::Color(white, white, white, 0);   // no white LED: mix white from R, G, B
#endif
    ring.setPixelColor(i, addColors(baseColor, twinkle));
  }
  ring.show();
}

// Draw one frame of the selected idle effect. (Solid glow is a steady half-level fill.)
void drawIdle(uint32_t now) {
  switch (cfg.idleFx) {
    case IFX_CANDLE:  drawIdleCandle(); break;
    case IFX_SPARKLE: drawIdleSparkle(); break;
    case IFX_SOLID:   fillRing(toRGBW(cfg.idleRGB, IDLE_MAX / 2)); break;
    default:          drawIdlePulse(now); break;
  }
}

// How often (ms) each idle effect redraws.
uint16_t idlePeriod() {
  switch (cfg.idleFx) {
    case IFX_CANDLE:  return 50;
    case IFX_SPARKLE: return 40;
    case IFX_SOLID:   return 200;
    default:          return IDLE_FRAME_MS;
  }
}


// ============================================================================
//  13. LED EFFECTS: TRIGGER
//  Played while the relay is closed, using colors 1 and 2. Each call draws
//  one step; the "Effect speed" setting sets the time between steps.
// ============================================================================

// Chase: alternating blocks of color 1 and color 2 rotating around the ring.
void drawChase() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    uint16_t seg = ((i + chaseOffset) / SEG_LEN) % 2;
    ring.setPixelColor(i, seg ? chase2 : chase1);
  }
  ring.show();
}

// Comet: two comets of color 1, opposite each other, over a faint glow of color 2.
void drawComet() {
  const int TAIL = 10;
  uint32_t bg = toRGBW(cfg.chase2RGB, 28);
  for (int i = 0; i < NUM_LEDS; i++) {
    int d1 = (chaseOffset + NUM_LEDS - i) % NUM_LEDS;                  // distance behind comet 1
    int d2 = (chaseOffset + NUM_LEDS / 2 + NUM_LEDS - i) % NUM_LEDS;   // distance behind comet 2
    int d = d1 < d2 ? d1 : d2;
    uint32_t c = bg;
    if (d < TAIL) {
      uint16_t sc = (uint16_t)(TAIL - d) * 255 / TAIL;
      sc = sc * sc / 255;                                              // tail fades quickly
      c = addColors(bg, toRGBW(cfg.chase1RGB, (uint8_t)sc));
    }
    ring.setPixelColor(i, c);
  }
  ring.show();
}

// Lightning: bright whole-ring flashes of color 2 over a dim glow of color 1,
// with random gaps (sometimes a quick double flash).
void tickLightning() {
  if (lgtCount == 0) {
    lgtFlash = !lgtFlash;
    if (lgtFlash) lgtCount = (uint8_t)random(1, 3);
    else          lgtCount = (random(10) < 3) ? (uint8_t)random(1, 3) : (uint8_t)random(6, 24);
  }
  lgtCount--;
  if (lgtFlash) fillRing(toRGBW(cfg.chase2RGB, (uint8_t)random(170, 256)));
  else          fillRing(toRGBW(cfg.chase1RGB, 24));
}

// Sparkle: random pixels pop in color 1 or 2 and fade out.
void tickTrigSparkle() {
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    fxLvl[i] = fxLvl[i] > 12 ? (uint8_t)(fxLvl[i] * 2 / 3) : 0;   // fade
  }
  for (int k = 0; k < 3; k++) {                                    // 3 new sparkles per step
    uint8_t idx = (uint8_t)random(NUM_LEDS);
    fxLvl[idx] = 255;
    fxSel[idx] = (uint8_t)random(2);                               // which color
  }
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    ring.setPixelColor(i, toRGBW(fxSel[i] ? cfg.chase2RGB : cfg.chase1RGB, fxLvl[i]));
  }
  ring.show();
}

// Advance the selected trigger effect by one step.
void tickTrigger() {
  switch (cfg.trigFx) {
    case TFX_COMET:
      chaseOffset = (chaseOffset + 1) % NUM_LEDS;
      drawComet();
      break;
    case TFX_LIGHTNING:
      tickLightning();
      break;
    case TFX_SPARKLE:
      tickTrigSparkle();
      break;
    default:
      chaseOffset = (chaseOffset + 1) % NUM_LEDS;
      drawChase();
      break;
  }
}


// ============================================================================
//  14. TRIGGERING THE RELAY
// ============================================================================

// Close the relay and start the trigger effect. Both run for the hold time,
// and IR is locked out until then (see serviceRelay() in section 20).
void trigger() {
  setRelay(true);
  relayClosed   = true;
  relayClosedAt = millis();
  chaseOffset   = 0;
  lastStep      = relayClosedAt;
  ledsDark      = false;
  resetFx();
  tickTrigger();
}

// Count a real IR trigger. (The "Test trigger" button isn't counted.)
void recordTrigger() {
  rolloverDay();
  allCount++;
  seasonCount++;
  todayCount++;
  saveStats();
}


// ============================================================================
//  15. SETTINGS WEB PAGE
//  Stored in flash. Before sending, handleRoot() swaps each {{PLACEHOLDER}}
//  for the current value:
//
//    {{HOLD}} {{STEP}} {{BRIGHT}}       numbers
//    {{IDLE}} {{C1}} {{C2}}             colors as #RRGGBB
//    {{IFXOPTS}} {{TFXOPTS}}            effect drop-down options
//    {{M0}} {{M1}} {{M2}}               IR mode selection
//    {{SCHED}} {{DEN}} {{DON}} {{DOFF}} schedule
//    {{DATE}} {{NOWM}} {{RTCNOTE}}      clock
//    {{FW}} {{BOARD}}                   firmware build, board type
//
//  Page sections: Statistics, Relay, LEDs, IR Mode, Schedule, Wi-Fi, Date and
//  time, Backup and restore, Firmware update. Live values (counts, last IR
//  code, device time) refresh every second from /status.
//
//  Look: dark blue page with light blue accents. All colors are the CSS
//  variables at the top of the <style> block. The Save and Test trigger
//  buttons live in a bar (.actions) that stays at the bottom of the screen.
// ============================================================================
static const char PAGE_HTML[] PROGMEM = R"rawliteral(<!doctype html>
<html data-theme="{{THEME}}"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="theme-color" content="#08162b">
<title>IR Trigger Setup</title>
<style>
/* ---- Colors: dark blue background, light blue accents. Change them all here. ---- */
:root{
  color-scheme:dark;
  --bg:#08162b;          /* page background */
  --panel:#0f2442;       /* section boxes */
  --field:#0a1b34;       /* inputs and time wheels */
  --line:#24507f;        /* borders */
  --line-soft:#1a3a63;   /* faint dividers */
  --text:#e8f3ff;
  --muted:#8fb4dc;       /* labels and hints */
  --accent:#58b0ff;      /* light blue: highlights, chart bars, picker band */
  --accent-soft:#a9d6ff; /* titles and links */
  --btn:#2f86e8;         /* main buttons */
  --btn-alt:#1b3b63;     /* secondary buttons */
  --ok:#7fe3ff;          /* success and live readouts */
  --warn:#ffc15e;        /* notes that need attention */
  --bar:rgba(8,22,43,.94); /* sticky bars */
}
/* Haunt mode: red theme */
:root[data-theme=red]{
  --bg:#2a0a0c; --panel:#3d1115; --field:#2e0b0f; --line:#8a2a30; --line-soft:#5c1c21;
  --text:#ffecec; --muted:#e0a0a4; --accent:#ff6b6b; --accent-soft:#ffb3b3;
  --btn:#d93636; --btn-alt:#5a1a1f; --ok:#ffd0a0; --bar:rgba(42,10,12,.94);
}
/* Any mode: gray theme */
:root[data-theme=gray]{
  --bg:#17191c; --panel:#22262b; --field:#1a1d21; --line:#4d545c; --line-soft:#363b41;
  --text:#eef0f2; --muted:#a3abb4; --accent:#b9c2cc; --accent-soft:#d8dde2;
  --btn:#6b7683; --btn-alt:#343a41; --ok:#d0d6dc; --bar:rgba(23,25,28,.94);
}

/* ---- Page and form controls ---- */
body{font-family:system-ui,sans-serif;background:var(--bg);color:var(--text);max-width:480px;margin:0 auto;padding:16px 16px 0}
h1{font-size:1.3rem;color:var(--accent-soft)}
fieldset{background:var(--panel);border:1px solid var(--line);border-radius:10px;margin:14px 0;padding:12px}
legend{color:var(--accent-soft);padding:0 6px}
label{display:block;margin:10px 0 4px;font-size:.9rem;color:var(--muted)}
input[type=number],input[type=date],input[type=password],input[type=text],select{width:100%;box-sizing:border-box;background:var(--field);color:var(--text);border:1px solid var(--line);border-radius:6px;padding:8px;font-size:1rem}
input[type=date]{display:block;-webkit-appearance:none;appearance:none;min-width:0;max-width:100%;min-height:2.6rem;text-align:center}
input[type=date]::-webkit-date-and-time-value{text-align:center;margin:0 auto}
input[type=date]::-webkit-datetime-edit{padding:0}
input:focus,select:focus{outline:2px solid var(--accent);outline-offset:1px}
input[type=range]{width:100%;accent-color:var(--accent)}
input[type=checkbox]{accent-color:var(--accent)}
input[type=file]{width:100%;color:var(--muted)}
input[type=file]::file-selector-button{background:var(--btn-alt);color:var(--accent-soft);border:1px solid var(--line);border-radius:6px;padding:6px 10px;margin-right:8px}
button{background:var(--btn);color:#fff;border:0;border-radius:8px;padding:12px 18px;font-size:1rem;margin:4px 8px 4px 0}
button.alt{background:var(--btn-alt);color:var(--accent-soft);box-shadow:inset 0 0 0 1px var(--line)}
small{color:var(--muted)}
a.lnk{color:var(--accent-soft)}
.ok{color:var(--ok)}
.note{color:var(--warn);font-size:.85rem;margin:6px 0}
.chk{display:flex;align-items:center;gap:8px}
.center{text-align:center}
.center button{margin:8px 0 4px}
.hint{display:block}

/* ---- Save and Test trigger bar: stays at the bottom of the screen while you scroll ---- */
.actions{position:sticky;bottom:0;z-index:10;display:flex;flex-wrap:wrap;gap:8px;margin:14px -16px 0;padding:10px 16px calc(10px + env(safe-area-inset-bottom));background:var(--bar);-webkit-backdrop-filter:blur(8px);backdrop-filter:blur(8px);border-top:1px solid var(--line)}
.actions button{flex:1;margin:0}
.actions .ok{flex:0 0 100%;font-size:.9rem}
.actions .ok:empty{display:none}

/* ---- Tab bar ---- */
.tabs{position:sticky;top:0;z-index:11;display:flex;gap:6px;margin:0 -16px;padding:8px 16px;background:var(--bar);-webkit-backdrop-filter:blur(8px);backdrop-filter:blur(8px);border-bottom:1px solid var(--line)}
.tabs button{flex:1;margin:0;padding:10px 4px;font-size:.9rem;background:var(--btn-alt);color:var(--accent-soft);box-shadow:inset 0 0 0 1px var(--line)}
.tabs button.on{background:var(--btn);color:#fff;box-shadow:inset 0 0 0 1px var(--accent)}
.tab{display:none}
.tab.on{display:block}

/* ---- Round color swatches ---- */
input[type=color]{-webkit-appearance:none;appearance:none;width:48px;height:48px;border:2px solid var(--line);border-radius:50%;padding:0;background:none;overflow:hidden;cursor:pointer}
input[type=color]::-webkit-color-swatch-wrapper{padding:0}
input[type=color]::-webkit-color-swatch{border:none;border-radius:50%}
input[type=color]::-moz-color-swatch{border:none;border-radius:50%}
.row{display:flex;gap:20px;align-items:center}
.row div{text-align:center}
.row label{margin-top:0}

/* ---- Schedule day buttons ---- */
.days{display:flex;gap:6px;margin:8px 0}
.chip{flex:1;padding:10px 0;margin:0;border-radius:8px;background:var(--field);color:var(--muted);font-size:.85rem;border:1px solid var(--line)}
.chip.sel{background:var(--btn);color:#fff;border-color:var(--accent)}
.chip.offd{opacity:.45;text-decoration:line-through}

/* ---- Statistics and chart ---- */
.stat{display:flex;justify-content:space-between;padding:6px 0;border-bottom:1px solid var(--line-soft)}
.stat b{color:#fff}
#st{font-family:monospace;font-size:.85rem;color:var(--ok);margin-top:4px}
#hist svg{width:100%;height:auto;display:block}
#hist line{stroke:var(--line)}
#hist text{fill:var(--muted)}
.bar{fill:var(--accent)}

/* ---- Scroll-wheel time picker (row height 36px must match IH in the script) ---- */
.wheel{display:flex;gap:8px;justify-content:center}
.wc{position:relative;width:64px;height:108px}
.col{height:108px;overflow-y:scroll;scroll-snap-type:y mandatory;text-align:center;scrollbar-width:none;background:var(--field);border-radius:8px}
.col::-webkit-scrollbar{display:none}
.it{height:36px;line-height:36px;scroll-snap-align:center;font-size:1.1rem}
.pad{height:36px}
.band{position:absolute;left:0;right:0;top:36px;height:36px;border-top:1px solid var(--accent);border-bottom:1px solid var(--accent);pointer-events:none}
</style></head><body>
<h1>IR Trigger Setup</h1>

<!-- ===== Tab bar ===== -->
<div class="tabs">
<button type="button" id="tb0" class="on" onclick="showTab(0)">Home</button>
<button type="button" id="tb1" onclick="showTab(1)">Setup</button>
<button type="button" id="tb2" onclick="showTab(2)">ESP Settings</button>
</div>

<!-- One form wraps every tab so Save sends all settings, whichever tab is showing.
     The clock, backup and firmware controls have no names or use their own requests,
     so they are not part of what Save sends. -->
<form id="f" method="POST" action="/save" onsubmit="return chk()">
<input type="hidden" name="keep" id="keep" value="">

<!-- ===== Tab 1: Home ===== -->
<div class="tab on" id="tab0">
<fieldset><legend>Statistics</legend>
<div class="stat"><span>All time count:</span><b id="sa">-</b></div>
<div class="stat"><span>Current season count (<span id="sn">-</span>):</span><b id="ss">-</b></div>
<div class="stat"><span>Today's count:</span><b id="sd">-</b></div>
<label>Last used:</label>
<div id="st">waiting...</div>
<label>Daily triggers, last 30 days:</label>
<div id="hist"></div>
<a class="lnk" href="/history.csv">Download history (CSV)</a>
</fieldset>
</div>

<!-- ===== Tab 2: Setup ===== -->
<div class="tab" id="tab1">
<fieldset><legend>IR Mode</legend>
<select name="mode" onchange="applyTheme(this.value)">
<option value="0"{{M0}}>Any</option>
<option value="1"{{M1}}>Haunt</option>
<option value="2"{{M2}}>Winterfest</option>
</select>
<small>Any: every IR code triggers. Haunt: only Haunt codes. Winterfest: only Winterfest codes. Switching to Haunt or Winterfest loads that mode's default colors and effects.</small>
</fieldset>
<fieldset><legend>Relay</legend>
<label>Hold time (ms, 50 to 60000)</label>
<input type="number" name="hold" min="50" max="60000" value="{{HOLD}}">
<small>Also the lockout time and how long the LED effect runs after a trigger.</small>
</fieldset>
<fieldset><legend>LEDs</legend>
<div class="row">
<div><label>Idle</label><input type="color" name="idle" value="{{IDLE}}"></div>
<div><label>Color 1</label><input type="color" name="c1" value="{{C1}}"></div>
<div><label>Color 2</label><input type="color" name="c2" value="{{C2}}"></div>
</div>
<label>Idle effect</label>
<select name="ifx">{{IFXOPTS}}</select>
<label>Trigger effect (uses colors 1 and 2)</label>
<select name="tfx">{{TFXOPTS}}</select>
<label>Effect speed (ms per step, 20 to 500, lower is faster)</label>
<input type="number" name="step" min="20" max="500" value="{{STEP}}">
<label>Brightness: <span id="bv">{{BRIGHT}}%</span></label>
<input type="range" name="bright" min="1" max="100" value="{{BRIGHT}}" oninput="document.getElementById('bv').textContent=this.value+'%'">
</fieldset>
<fieldset><legend>Schedule</legend>
<label class="chk"><input type="checkbox" name="sched" value="1" {{SCHED}}> Use weekly schedule</label>
<div class="days" id="days"></div>
<label class="chk"><input type="checkbox" id="dayact"> <span id="dayname">Sunday</span> is active</label>
<label>On at</label>
<div class="wheel" id="wOn" data-name="w_on" data-val="0"></div>
<label>Off at</label>
<div class="wheel" id="wOff" data-name="w_off" data-val="0"></div>
<div class="center"><button type="button" class="alt" onclick="copyDay()">Copy these hours to all days</button></div>
<small class="hint">Tap a day to edit it. Crossed-out days are off. An off time earlier than the on time runs past midnight into the next day. When off, the LED ring is dark and IR triggers are ignored.</small>
<div id="act" class="note"></div>
</fieldset>
</div>

<!-- ===== Tab 3: ESP Settings ===== -->
<div class="tab" id="tab2">
<fieldset><legend>Device name</legend>
<label>Name (1 to 32 characters)</label>
<input type="text" name="devname" id="dn" maxlength="32" value="{{DEVNAME}}" autocomplete="off" autocapitalize="off" spellcheck="false">
<small>This is also the Wi-Fi network name. After you press Save, rejoin the network using the new name.</small>
</fieldset>

<fieldset id="clk"><legend>Date and time</legend>
<div>Device time: <b id="now">-</b></div>
<div class="note">{{RTCNOTE}}</div>
<label>Date</label>
<input type="date" id="cd" value="{{DATE}}">
<label>Time</label>
<div class="wheel" data-name="tm" data-val="{{NOWM}}"></div>
<button type="button" onclick="setClock()">Set clock</button>
<button type="button" class="alt" onclick="useDev()">Use this device's time</button>
</fieldset>
<fieldset><legend>Wi-Fi password</legend>
<label>New password (8 to 63 characters, leave blank to keep the current one)</label>
<input type="password" name="appass" id="pw1" autocomplete="new-password" maxlength="63">
<label>Confirm new password</label>
<input type="password" name="appass2" id="pw2" autocomplete="new-password" maxlength="63">
<small>Changing it disconnects you, so rejoin the network with the new password. Wi-Fi turns itself off 10 minutes after power-up: cycle the power to turn it back on.</small>
</fieldset>
<fieldset><legend>Backup and restore</legend>
<a class="lnk" href="/backup">Download settings backup</a>
<label>Restore from a backup file</label>
<input type="file" accept=".json,application/json" onchange="restoreFile(this)">
<small>Loads the file into the settings above, then press Save to apply it. The Wi-Fi password, network name, clock and statistics are not included.</small>
</fieldset>
<fieldset><legend>Firmware update</legend>
<div>Current version: <b>{{FW}}</b></div>
<label>Choose firmware.bin</label>
<input type="file" id="fw" accept=".bin">
<button type="button" onclick="uploadFw()">Upload and install</button>
<div id="fwst" class="note"></div>
<small>Use the app image (firmware.bin) built for this board ({{BOARD}}), not a merged or factory file. Settings and counts are kept, and the device restarts afterwards. Use a normal browser window for this, not the sign-in popup.</small>
</fieldset>
</div>

</form>

<!-- ===== Sticky Save / Test trigger bar. It sits outside the form so it can follow the
     whole page; the Save button submits the form above through its form="f" attribute.
     Status messages (Saved, errors, test results) appear here too. ===== -->
<div class="actions">
<div id="ok" class="ok"></div>
<button type="submit" form="f">Save</button>
<button type="button" class="alt" onclick="fetch('/test',{method:'POST'}).then(function(r){return r.text();}).then(msg)">Test trigger</button>
</div>

<script>
/* ===== Helpers ===== */
var IH = 36;   /* height of one time-picker row in px (matches the .it CSS) */
function $(i) { return document.getElementById(i); }

/* Show a message in the sticky bar for 5 seconds */
function msg(t) {
  var o = $('ok');
  o.textContent = t;
  setTimeout(function () { if (o.textContent === t) o.textContent = ''; }, 5000);
}

/* ===== Tabs =====
   Wheels inside a hidden tab can't be scrolled, so each wheel is set again to
   its stored value whenever its tab is shown. */
var loading = false;  /* true while wheels are being moved, so they don't overwrite the schedule */
function showTab(n) {
  for (var i = 0; i < 3; i++) {
    $('tab' + i).className = 'tab' + (i === n ? ' on' : '');
    $('tb' + i).className = (i === n ? 'on' : '');
  }
  loading = true;
  var w = $('tab' + n).querySelectorAll('.wheel');
  for (var k = 0; k < w.length; k++) w[k].setVal(parseInt(w[k]._hid.value, 10) || 0);
  setTimeout(function () { loading = false; }, 250);
  try { sessionStorage.setItem('tab', n); } catch (e) {}
  window.scrollTo(0, 0);
}

/* ===== Color theme: gray = Any, red = Haunt, blue = Winterfest ===== */
var THEMES = ['gray', 'red', 'blue'];
var THEME_BG = ['#17191c', '#2a0a0c', '#08162b'];
function applyTheme(m) {
  m = parseInt(m, 10); if (!(m >= 0 && m <= 2)) m = 0;
  document.documentElement.setAttribute('data-theme', THEMES[m]);
  var t = document.querySelector('meta[name=theme-color]'); if (t) t.setAttribute('content', THEME_BG[m]);
}

/* ===== Scroll-wheel time picker =====
   Each .wheel becomes three scrolling columns (hour, minute, AM/PM) plus a
   hidden input holding the time as minutes after midnight. */
function idx(w) {
  var i = Math.round(w._col.scrollTop / IH);
  return Math.max(0, Math.min(w._n - 1, i));
}
function setIdx(w, i) { w._col.scrollTop = i * IH; }

function mkCol(items, onch) {
  var w = document.createElement('div'); w.className = 'wc';
  var c = document.createElement('div'); c.className = 'col';
  var p = document.createElement('div'); p.className = 'pad'; c.appendChild(p);
  for (var i = 0; i < items.length; i++) {
    var d = document.createElement('div'); d.className = 'it'; d.textContent = items[i]; c.appendChild(d);
  }
  var q = document.createElement('div'); q.className = 'pad'; c.appendChild(q);
  var b = document.createElement('div'); b.className = 'band';
  w.appendChild(c); w.appendChild(b);
  c.addEventListener('scroll', onch);
  w._col = c; w._n = items.length;
  return w;
}

function makeWheel(el) {
  var hrs = [], mins = [];
  for (var i = 1; i <= 12; i++) hrs.push(String(i));
  for (var j = 0; j < 60; j++) mins.push(j < 10 ? '0' + j : String(j));
  var hid = document.createElement('input'); hid.type = 'hidden'; hid.name = el.getAttribute('data-name');
  var H, M, A;
  function upd() {
    var h = idx(H) + 1, m = idx(M), a = idx(A);
    hid.value = ((h % 12) + (a ? 12 : 0)) * 60 + m;
    if (el.onWheel) el.onWheel(parseInt(hid.value, 10));
  }
  H = mkCol(hrs, upd); M = mkCol(mins, upd); A = mkCol(['AM', 'PM'], upd);
  el.appendChild(H); el.appendChild(M); el.appendChild(A); el.appendChild(hid);
  el._hid = hid;
  el.setVal = function (v) {
    var h24 = Math.floor(v / 60), m = v % 60, a = h24 >= 12 ? 1 : 0, h = h24 % 12;
    if (h === 0) h = 12;
    setIdx(H, h - 1); setIdx(M, m); setIdx(A, a); hid.value = v;
  };
  el.setVal(parseInt(el.getAttribute('data-val'), 10) || 0);
}

var ws = document.querySelectorAll('.wheel');
for (var k = 0; k < ws.length; k++) makeWheel(ws[k]);

/* ===== Weekly schedule =====
   SCH holds all 7 days while you edit. On Save it is copied into hidden
   form fields (den, don0..don6, doff0..doff6). */
var DN = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'];
var DFULL = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
var SCH = { en: {{DEN}}, on: [{{DON}}], off: [{{DOFF}}] };
var sel = 0;          /* day being edited */

function drawDays() {
  var h = '';
  for (var i = 0; i < 7; i++) {
    h += '<button type="button" class="chip' + (i === sel ? ' sel' : '') + (((SCH.en >> i) & 1) ? '' : ' offd') +
         '" onclick="pickDay(' + i + ')">' + DN[i] + '</button>';
  }
  $('days').innerHTML = h;
  $('dayname').textContent = DFULL[sel];
  $('dayact').checked = !!((SCH.en >> sel) & 1);
}

function pickDay(i) {
  loading = true;
  sel = i; drawDays();
  $('wOn').setVal(SCH.on[i]); $('wOff').setVal(SCH.off[i]);
  setTimeout(function () { loading = false; }, 250);
}

$('dayact').onchange = function () {
  if (this.checked) SCH.en |= (1 << sel); else SCH.en &= ~(1 << sel);
  drawDays();
};
$('wOn').onWheel  = function (v) { if (!loading) SCH.on[sel] = v; };
$('wOff').onWheel = function (v) { if (!loading) SCH.off[sel] = v; };

function copyDay() {
  for (var i = 0; i < 7; i++) { SCH.on[i] = SCH.on[sel]; SCH.off[i] = SCH.off[sel]; }
  msg('Hours copied to all days.');
}

function hidf(n, v) {
  var i = document.createElement('input');
  i.type = 'hidden'; i.name = n; i.value = v; i.className = 'sh';
  document.forms[0].appendChild(i);
}
function syncSched() {
  var o = document.querySelectorAll('.sh');
  for (var i = 0; i < o.length; i++) o[i].parentNode.removeChild(o[i]);
  hidf('den', SCH.en);
  for (var d = 0; d < 7; d++) { hidf('don' + d, SCH.on[d]); hidf('doff' + d, SCH.off[d]); }
}
pickDay(new Date().getDay());   /* start on today's day */

/* Reopen the tab you were on (e.g. after Save reloads the page) */
var t0 = 0;
try { t0 = parseInt(sessionStorage.getItem('tab'), 10) || 0; } catch (e) {}
showTab(t0 > 2 ? 0 : t0);
applyTheme(document.forms[0].elements.mode.value);

/* ===== Save: copy the schedule into the form and check the password ===== */
function chk() {
  syncSched();
  var a = $('pw1').value, b = $('pw2').value;
  if (!a && !b) return true;
  if (a !== b) { msg('Passwords do not match.'); return false; }
  if (a.length < 8 || a.length > 63) { msg('Password must be 8 to 63 characters.'); return false; }
  if (!/^[\x20-\x7E]+$/.test(a)) { msg('Use plain letters, numbers and symbols only.'); return false; }
  return true;
}

/* ===== Clock ===== */
function setClock() {
  var tm = document.querySelector('#clk input[name=tm]').value;
  fetch('/settime', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: 'date=' + encodeURIComponent($('cd').value) + '&tm=' + tm
  }).then(function (r) { return r.text(); }).then(msg).catch(function () { msg('Failed'); });
}

/* Fill the date and time with this phone's clock (press Set clock to apply) */
function useDev() {
  var d = new Date(), m = d.getMonth() + 1, dd = d.getDate();
  $('cd').value = d.getFullYear() + '-' + (m < 10 ? '0' : '') + m + '-' + (dd < 10 ? '0' : '') + dd;
  document.querySelector('#clk .wheel').setVal(d.getHours() * 60 + d.getMinutes());
}

/* ===== Restore a backup: checks the file, fills the form, Save applies it ===== */
function restoreFile(inp) {
  var f = inp.files[0]; if (!f) return;
  var r = new FileReader();
  r.onload = function () {
    try {
      var j = JSON.parse(r.result);
      if (!j || j.v !== 1) throw 0;
      function num(v, a, b) { v = parseInt(v, 10); if (isNaN(v) || v < a || v > b) throw 0; return v; }
      function col(v) { if (!/^#[0-9A-Fa-f]{6}$/.test(v)) throw 0; return v; }
      var hold = num(j.hold, 50, 60000), step = num(j.step, 20, 500), bright = num(j.bright, 1, 100);
      var mode = num(j.mode, 0, 2), ifx = num(j.ifx, 0, 3), tfx = num(j.tfx, 0, 3), den = num(j.den, 0, 127);
      var idle = col(j.idle), c1 = col(j.c1), c2 = col(j.c2);
      if (!j.don || !j.doff || j.don.length !== 7 || j.doff.length !== 7) throw 0;
      var on = [], off = [];
      for (var i = 0; i < 7; i++) { on.push(num(j.don[i], 0, 1439)); off.push(num(j.doff[i], 0, 1439)); }

      var F = document.forms[0].elements;
      F.hold.value = hold; F.step.value = step; F.bright.value = bright; $('bv').textContent = bright + '%';
      F.mode.value = mode; applyTheme(mode); F.ifx.value = ifx; F.tfx.value = tfx;
      F.idle.value = idle; F.c1.value = c1; F.c2.value = c2;
      F.sched.checked = !!j.sched;
      SCH.en = den; SCH.on = on; SCH.off = off; pickDay(sel);
      $('keep').value = '1';   /* tells the device not to load mode presets over the backup */
      msg('Backup loaded. Press Save to apply it.');
    } catch (e) { msg('That file is not a valid settings backup.'); }
    inp.value = '';
  };
  r.readAsText(f);
}

/* ===== Firmware update ===== */
function uploadFw() {
  var f = $('fw').files[0];
  if (!f) { msg('Choose a firmware .bin file first.'); return; }
  if (!confirm('Install this firmware? The device will restart.')) return;
  var x = new XMLHttpRequest();
  x.open('POST', '/update');
  x.upload.onprogress = function (e) {
    if (e.lengthComputable) $('fwst').textContent = 'Uploading ' + Math.round(e.loaded / e.total * 100) + '%';
  };
  x.onload = function () {
    $('fwst').textContent = x.responseText + (x.status === 200 ? ' Reconnect in about 15 seconds.' : '');
  };
  x.onerror = function () {
    $('fwst').textContent = 'Connection lost. If it is restarting, reconnect in about 15 seconds.';
  };
  var fd = new FormData(); fd.append('firmware', f);
  x.send(fd);
}

/* ===== Message after Save (the device redirects back with ?saved=1 etc.) ===== */
var q = location.search;
var m = [];
if (q.indexOf('pwerr') >= 0)  m.push('The password was not changed (8 to 63 characters, both fields must match).');
if (q.indexOf('nmerr') >= 0)  m.push('The device name was not changed (1 to 32 plain characters).');
if (q.indexOf('pw=1') >= 0)   m.push('Wi-Fi password changed.');
if (q.indexOf('nm=1') >= 0)   m.push('Device name changed.');
if (q.indexOf('pw=1') >= 0 || q.indexOf('nm=1') >= 0) m.push('Rejoin the network with the new details.');
if (q.indexOf('saved') >= 0)  msg('Saved. ' + m.join(' '));

/* ===== Live status, every second ===== */
function poll() {
  fetch('/status').then(function (r) { return r.json(); }).then(function (j) {
    $('sa').textContent = j.all; $('ss').textContent = j.season; $('sn').textContent = j.sname; $('sd').textContent = j.today;
    $('st').textContent = j.has
      ? j.proto + '  addr ' + j.addr + '  cmd ' + j.cmd + '  (' + Math.round(j.ago / 1000) + 's ago)' + (j.trig ? ' - triggered' : ' - ignored')
      : 'none yet';
    $('now').textContent = j.now;
    $('act').textContent = j.act ? '' : 'Currently outside the schedule: LEDs and IR are off.';
  }).catch(function () {});
}

/* ===== 30-day bar chart, every 30 seconds ===== */
function drawHist() {
  fetch('/history.json').then(function (r) { return r.json(); }).then(function (j) {
    var map = {};
    for (var i = 0; i < j.days.length; i++) { var k = j.days[i][0]; map[k] = (map[k] || 0) + j.days[i][1]; }
    var t = j.today;
    if (t < 20200101) { $('hist').textContent = 'Set the date and time to start the history.'; return; }

    /* One bar per day, ending today */
    var base = new Date(Math.floor(t / 10000), Math.floor(t / 100) % 100 - 1, t % 100);
    var bars = [], max = 1;
    for (var n = 29; n >= 0; n--) {
      var dt = new Date(base.getFullYear(), base.getMonth(), base.getDate() - n);
      var key = dt.getFullYear() * 10000 + (dt.getMonth() + 1) * 100 + dt.getDate();
      var c = map[key] || 0; if (c > max) max = c; bars.push({ k: key, c: c });
    }

    var s = '<svg viewBox="0 0 300 96" role="img">';
    for (var b = 0; b < bars.length; b++) {
      var h = Math.round(bars[b].c / max * 66);
      var ds = String(bars[b].k);
      s += '<rect class="bar" x="' + (b * 10 + 1) + '" y="' + (76 - h) + '" width="8" height="' + Math.max(h, bars[b].c ? 1 : 0) +
           '"><title>' + ds.slice(4, 6) + '/' + ds.slice(6) + ': ' + bars[b].c + '</title></rect>';
    }
    var f0 = String(bars[0].k), f1 = String(bars[bars.length - 1].k);
    s += '<line x1="0" y1="76.5" x2="300" y2="76.5" />';
    s += '<text x="0" y="90" font-size="9">' + f0.slice(4, 6) + '/' + f0.slice(6) + '</text>';
    s += '<text x="300" y="90" font-size="9" text-anchor="end">' + f1.slice(4, 6) + '/' + f1.slice(6) + '</text>';
    s += '<text x="0" y="8" font-size="9">max ' + max + '</text></svg>';
    $('hist').innerHTML = s;
  }).catch(function () {});
}

setInterval(poll, 1000); poll();
setInterval(drawHist, 30000); drawHist();
</script></body></html>)rawliteral";


// ============================================================================
//  16. WEB REQUEST HANDLERS
//
//    GET  /              settings page
//    POST /save          save the settings form
//    POST /settime       set the clock
//    POST /test          fire a test trigger (not counted)
//    GET  /status        live values for the page (JSON)
//    GET  /history.json  daily counts for the chart
//    GET  /history.csv   daily counts as a download
//    GET  /backup        settings backup download (JSON)
//    POST /update        firmware upload (section 17)
//    anything else       sent to the settings page (section 18)
// ============================================================================

// ---- GET / : fill in the page template and send it --------------------------
void handleRoot() {
  String page = PAGE_HTML;

  // Relay and LEDs
  page.replace("{{HOLD}}", String(cfg.holdMs));
  page.replace("{{IDLE}}", colorToHex(cfg.idleRGB));
  page.replace("{{C1}}", colorToHex(cfg.chase1RGB));
  page.replace("{{C2}}", colorToHex(cfg.chase2RGB));
  page.replace("{{STEP}}", String(cfg.stepMs));
  page.replace("{{BRIGHT}}", String(cfg.brightPct));
  page.replace("{{IFXOPTS}}", fxOptions(IDLE_FX_NAMES, IFX_COUNT, cfg.idleFx));
  page.replace("{{TFXOPTS}}", fxOptions(TRIG_FX_NAMES, TFX_COUNT, cfg.trigFx));

  // Color theme follows the IR mode: Any = gray, Haunt = red, Winterfest = blue
  page.replace("{{THEME}}", cfg.irMode == MODE_HAUNT ? "red" : cfg.irMode == MODE_WINTER ? "blue" : "gray");

  // IR mode
  page.replace("{{M0}}", cfg.irMode == MODE_ANY    ? " selected" : "");
  page.replace("{{M1}}", cfg.irMode == MODE_HAUNT  ? " selected" : "");
  page.replace("{{M2}}", cfg.irMode == MODE_WINTER ? " selected" : "");

  // Schedule
  page.replace("{{SCHED}}", cfg.schedOn ? "checked" : "");
  page.replace("{{DEN}}", String((unsigned)cfg.dayEn));
  page.replace("{{DON}}", joinU16(cfg.dayOn, 7));
  page.replace("{{DOFF}}", joinU16(cfg.dayOff, 7));

  // Device name (escaped, since it goes inside an HTML attribute)
  String dn = apSsid;
  dn.replace("&", "&amp;"); dn.replace("\"", "&quot;"); dn.replace("<", "&lt;"); dn.replace(">", "&gt;");
  page.replace("{{DEVNAME}}", dn);

  // Firmware
  page.replace("{{FW}}", FW_VERSION);
  page.replace("{{BOARD}}", BOARD_NAME);

  // Clock
  char d[12];
  snprintf(d, sizeof(d), "%04d-%02d-%02d", cachedNow.year(), cachedNow.month(), cachedNow.day());
  page.replace("{{DATE}}", d);
  page.replace("{{NOWM}}", String(cachedNow.hour() * 60 + cachedNow.minute()));

  const char* note;
  if (!rtcOk)            note = "DS3231 not detected. Using the internal clock, which resets when power is removed.";
  else if (rtcLostPower) note = "DS3231 lost power (check the battery). Set the date and time.";
  else                   note = "DS3231 detected.";
  page.replace("{{RTCNOTE}}", note);

  server.send(200, "text/html", page);
}

// ---- POST /save : read the form, check each value, save, reload the page -----
void handleSave() {
  long v;
  uint32_t c;

  // ---- Relay ----
  if (argClamped("hold", 50, 60000, v)) cfg.holdMs = (uint32_t)v;

  // Remember the current look so we can tell what the user changed by hand
  // (needed for the seasonal presets below).
  const bool     keep    = server.arg("keep") == "1";   // set by the page after restoring a backup
  const uint8_t  oldMode = cfg.irMode;
  const uint32_t oldIdle = cfg.idleRGB, oldC1 = cfg.chase1RGB, oldC2 = cfg.chase2RGB;
  const uint8_t  oldIfx  = cfg.idleFx,  oldTfx = cfg.trigFx;

  // ---- LEDs ----
  if (parseColor(server.arg("idle"), c)) cfg.idleRGB   = c;
  if (parseColor(server.arg("c1"), c))   cfg.chase1RGB = c;
  if (parseColor(server.arg("c2"), c))   cfg.chase2RGB = c;
  if (argInRange("ifx", 0, IFX_COUNT - 1, v)) cfg.idleFx = (uint8_t)v;
  if (argInRange("tfx", 0, TFX_COUNT - 1, v)) cfg.trigFx = (uint8_t)v;
  if (argClamped("step", 20, 500, v))         cfg.stepMs = (uint16_t)v;
  if (argClamped("bright", 1, 100, v))        cfg.brightPct = (uint8_t)v;

  // ---- IR mode ----
  if (argInRange("mode", MODE_ANY, MODE_WINTER, v)) {
    cfg.irMode = (uint8_t)v;

    // Switching to Haunt or Winterfest loads that mode's preset colors and
    // effects, except anything changed by hand in this same save, and never
    // over a restored backup.
    if (!keep && cfg.irMode != oldMode && cfg.irMode != MODE_ANY) {
      const Preset &pr = (cfg.irMode == MODE_HAUNT) ? PRESET_HAUNT : PRESET_WINTER;
      if (cfg.idleRGB   == oldIdle) cfg.idleRGB   = pr.idle;
      if (cfg.chase1RGB == oldC1)   cfg.chase1RGB = pr.chase1;
      if (cfg.chase2RGB == oldC2)   cfg.chase2RGB = pr.chase2;
      if (cfg.idleFx    == oldIfx)  cfg.idleFx    = pr.idleFx;
      if (cfg.trigFx    == oldTfx)  cfg.trigFx    = pr.trigFx;
    }

    // The season count starts over when switching between Haunt and Winterfest.
    if (cfg.irMode != MODE_ANY && cfg.irMode != seasonMode) {
      seasonMode = cfg.irMode;
      seasonCount = 0;
      saveStats();
    }
  }

  // ---- Schedule ----
  cfg.schedOn = server.hasArg("sched");   // unchecked boxes aren't sent at all
  if (server.hasArg("den")) cfg.dayEn = (uint8_t)(server.arg("den").toInt() & 0x7F);
  for (int d = 0; d < 7; d++) {
    if (argInRange("don"  + String(d), 0, 1439, v)) cfg.dayOn[d]  = (uint16_t)v;
    if (argInRange("doff" + String(d), 0, 1439, v)) cfg.dayOff[d] = (uint16_t)v;
  }

  // ---- Wi-Fi password (blank keeps the current one) ----
  bool pwChanged = false, pwErr = false;
  String np  = server.arg("appass");
  String np2 = server.arg("appass2");
  if (np.length() > 0 || np2.length() > 0) {
    bool ok = (np == np2) && np.length() >= 8 && np.length() <= 63;
    for (unsigned i = 0; ok && i < np.length(); i++) {
      if (np[i] < 0x20 || np[i] > 0x7E) ok = false;   // printable ASCII only
    }
    if (ok) {
      apPass = np;
      saveApPass();
      pwChanged = true;
      apRestartPending = true;
      apRestartAt = millis() + 1500;   // let this reply go out before Wi-Fi restarts
    } else {
      pwErr = true;
    }
  }

  // ---- Device name (also the Wi-Fi network name) ----
  bool nmChanged = false, nmErr = false;
  if (server.hasArg("devname")) {
    String nn = server.arg("devname");
    nn.trim();
    if (nn != apSsid) {
      if (validDeviceName(nn)) {
        apSsid = nn;
        saveDeviceName();
        nmChanged = true;
        apRestartPending = true;
        apRestartAt = millis() + 1500;   // let this reply go out before Wi-Fi restarts
      } else {
        nmErr = true;
      }
    }
  }

  // ---- Apply and save ----
  applyColors();
  applyBrightness();
  resetFx();
  saveSettings();
  tickClock();

  // Send the browser back to the page, which shows a "Saved" message.
  String loc = "/?saved=1";
  if (pwChanged) loc += "&pw=1";
  if (pwErr)     loc += "&pwerr=1";
  if (nmChanged) loc += "&nm=1";
  if (nmErr)     loc += "&nmerr=1";
  server.sendHeader("Location", loc);
  server.send(303);
}

// ---- POST /settime : date=YYYY-MM-DD, tm=minutes after midnight -------------
// Sets the DS3231 (if present) and the internal clock.
void handleSetTime() {
  int y, mo, d;
  if (sscanf(server.arg("date").c_str(), "%d-%d-%d", &y, &mo, &d) != 3 ||
      y < 2000 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31) {
    server.send(400, "text/plain", "Invalid date");
    return;
  }
  long tm = server.arg("tm").toInt();
  if (tm < 0 || tm > 1439) {
    server.send(400, "text/plain", "Invalid time");
    return;
  }

  DateTime dt(y, mo, d, tm / 60, tm % 60, 0);
  if (rtcOk) rtc.adjust(dt);
  struct timeval tv = { (time_t)dt.unixtime(), 0 };
  settimeofday(&tv, nullptr);
  rtcLostPower = false;
  tickClock();

  Serial.printf("Clock set to %s\n", fmtNow().c_str());
  server.send(200, "text/plain", "Clock set");
}

// ---- GET /status : live values, polled by the page every second -------------
void handleStatus() {
  char buf[320];
  snprintf(buf, sizeof(buf),
           "{\"all\":%lu,\"season\":%lu,\"sname\":\"%s\",\"today\":%lu,\"now\":\"%s\",\"act\":%s,"
           "\"has\":%s,\"proto\":\"%s\",\"addr\":\"0x%04X\",\"cmd\":\"0x%04X\",\"ago\":%lu,\"trig\":%s}",
           (unsigned long)allCount, (unsigned long)seasonCount,
           seasonMode == 0 ? "none yet" : MODE_NAMES[seasonMode],
           (unsigned long)todayCount, fmtNow().c_str(),
           scheduleActive ? "true" : "false",
           haveLast ? "true" : "false", lastProto.c_str(), lastAddr, lastCmd,
           (unsigned long)(haveLast ? millis() - lastMs : 0), lastTrig ? "true" : "false");
  server.send(200, "application/json", buf);
}

// ---- GET /history.json : {"today":yyyymmdd,"days":[[yyyymmdd,count],...]} ---
// The last entry is always today's running count.
void handleHistJson() {
  String o = "{\"today\":" + String((unsigned long)todayKey) + ",\"days\":[";
  for (uint8_t i = 0; i < histN; i++) {
    o += "[" + String((unsigned long)hist[i].key) + "," + String((unsigned long)hist[i].count) + "],";
  }
  o += "[" + String((unsigned long)todayKey) + "," + String((unsigned long)todayCount) + "]]}";
  server.send(200, "application/json", o);
}

// ---- GET /history.csv : "date,count" rows, including today ------------------
void appendCsvRow(String &out, uint32_t key, uint32_t count) {
  char b[40];
  snprintf(b, sizeof(b), "%04lu-%02lu-%02lu,%lu\n",
           (unsigned long)(key / 10000), (unsigned long)((key / 100) % 100),
           (unsigned long)(key % 100), (unsigned long)count);
  out += b;
}

void handleHistCsv() {
  String out = "date,count\n";
  for (uint8_t i = 0; i < histN; i++) appendCsvRow(out, hist[i].key, hist[i].count);
  if (todayKey >= 20200101UL) appendCsvRow(out, todayKey, todayCount);
  server.sendHeader("Content-Disposition", "attachment; filename=\"trigger-history.csv\"");
  server.send(200, "text/csv", out);
}

// ---- GET /backup : settings as a JSON file ----------------------------------
// Format version "v":1. The Wi-Fi password, name, clock and stats aren't included.
void handleBackup() {
  String o = "{\"v\":1";
  o += ",\"hold\":"   + String((unsigned long)cfg.holdMs);
  o += ",\"idle\":\"" + colorToHex(cfg.idleRGB) + "\"";
  o += ",\"c1\":\""   + colorToHex(cfg.chase1RGB) + "\"";
  o += ",\"c2\":\""   + colorToHex(cfg.chase2RGB) + "\"";
  o += ",\"step\":"   + String((unsigned)cfg.stepMs);
  o += ",\"bright\":" + String((unsigned)cfg.brightPct);
  o += ",\"mode\":"   + String((unsigned)cfg.irMode);
  o += ",\"ifx\":"    + String((unsigned)cfg.idleFx);
  o += ",\"tfx\":"    + String((unsigned)cfg.trigFx);
  o += ",\"sched\":"  + String(cfg.schedOn ? "true" : "false");
  o += ",\"den\":"    + String((unsigned)cfg.dayEn);
  o += ",\"don\":["   + joinU16(cfg.dayOn, 7) + "]";
  o += ",\"doff\":["  + joinU16(cfg.dayOff, 7) + "]}";
  server.sendHeader("Content-Disposition", "attachment; filename=\"ir-trigger-settings.json\"");
  server.send(200, "application/json", o);
}

// ---- POST /test : fire the relay and effect once, without counting it -------
// Follows the same lockout and schedule rules as a real IR trigger.
void handleTest() {
  if (relayClosed) {
    server.send(200, "text/plain", "Ignored: relay is still holding");
    return;
  }
  if (!scheduleActive) {
    server.send(200, "text/plain", "Ignored: outside scheduled hours");
    return;
  }
  trigger();
  Serial.println("TRIGGERED  (web test, not counted)");
  server.send(200, "text/plain", "Triggered (test, not counted)");
}


// ============================================================================
//  17. WIRELESS FIRMWARE UPDATE
//  The page uploads firmware.bin to POST /update. handleUpdateUpload() writes
//  it to flash as it arrives; handleUpdateDone() replies and schedules a
//  restart. Settings and stats are kept, since they live in a separate area
//  of flash.
// ============================================================================
bool otaWrongChip = false;   // the uploaded file was built for a different chip

void handleUpdateDone() {
  if (otaWrongChip) {
    server.send(400, "text/plain", "Wrong firmware: this file isn't built for " BOARD_NAME ". Nothing was installed.");
  } else if (Update.hasError()) {
    server.send(500, "text/plain", String("Update failed (error ") + String((int)Update.getError()) + ").");
  } else {
    server.send(200, "text/plain", "Update installed. Restarting.");
    rebootPending = true;
    rebootAt = millis() + 1500;   // let this reply go out before restarting
  }
}

void handleUpdateUpload() {
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    setRelay(false);              // open the relay while the upload keeps the loop busy
    relayClosed = false;
    otaWrongChip = false;
    Serial.printf("OTA start: %s\n", up.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(Serial);
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (otaWrongChip) return;   // already refused; ignore the rest of the file

    // The first chunk holds the image header. Bytes 12-13 are the chip ID.
    if (Update.progress() == 0 && up.currentSize >= 14 && up.buf[0] == 0xE9) {
      uint16_t chip = up.buf[12] | (up.buf[13] << 8);
      if (chip != FW_CHIP_ID) {
        Serial.printf("OTA refused: image chip ID 0x%04X, this board is 0x%04X (%s)\n",
                      chip, FW_CHIP_ID, BOARD_NAME);
        otaWrongChip = true;
        Update.abort();
        return;
      }
    }
    if (Update.write(up.buf, up.currentSize) != up.currentSize) Update.printError(Serial);
  } else if (up.status == UPLOAD_FILE_END) {
    if (otaWrongChip) return;
    if (Update.end(true)) Serial.printf("OTA done: %u bytes\n", (unsigned)up.totalSize);
    else Update.printError(Serial);
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
  }
}


// ============================================================================
//  18. CAPTIVE PORTAL
//  When a phone joins, it checks a web address to see if there's internet.
//  The DNS server answers every name with this device's address, and any
//  unknown page is redirected here, so the phone pops up the settings page.
// ============================================================================
void handleNotFound() {
  server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
  server.send(302, "text/plain", "");
}


// ============================================================================
//  19. SETUP (runs once at power-up)
// ============================================================================
void setup() {
  Serial.begin(115200);

  // Relay first, so the output is open from the start
  pinMode(RELAY_PIN, OUTPUT);
  setRelay(false);

  // Saved settings and device name
  loadSettings();
  loadDeviceName();
  applySavedName();
  resetFx();

  // Real-time clock
  Wire.begin(SDA_PIN, SCL_PIN);
  rtcOk = rtc.begin(&Wire);
  rtcLostPower = rtcOk && rtc.lostPower();
  Serial.printf("DS3231: %s\n", rtcOk ? (rtcLostPower ? "found, time lost" : "found") : "not found");
  tickClock();

  // LED ring (dark if starting outside the schedule)
  ring.begin();
  applyBrightness();
  ring.clear();
  ring.show();
  if (scheduleActive) drawIdle(millis()); else ledsDark = true;

  // IR receiver
  IrReceiver.begin(IR_PIN, DISABLE_LED_FEEDBACK);

  // Wi-Fi access point and captive portal DNS
  WiFi.mode(WIFI_AP);
  WiFi.softAP(apSsid.c_str(), apPass.c_str());
  dns.start(53, "*", WiFi.softAPIP());

  // Web pages (see the list in section 16)
  server.on("/",             HTTP_GET,  handleRoot);
  server.on("/save",         HTTP_POST, handleSave);
  server.on("/settime",      HTTP_POST, handleSetTime);
  server.on("/status",       HTTP_GET,  handleStatus);
  server.on("/test",         HTTP_POST, handleTest);
  server.on("/history.json", HTTP_GET,  handleHistJson);
  server.on("/history.csv",  HTTP_GET,  handleHistCsv);
  server.on("/backup",       HTTP_GET,  handleBackup);
  server.on("/update",       HTTP_POST, handleUpdateDone, handleUpdateUpload);
  server.onNotFound(handleNotFound);
  server.begin();

  Serial.printf("AP \"%s\" up, settings page at http://%s/  (%s)\n",
                apSsid.c_str(), WiFi.softAPIP().toString().c_str(), FW_VERSION);
}


// ============================================================================
//  20. LOOP AND THE TASKS IT RUNS
//  loop() runs continuously. Each task below does a small amount of work and
//  returns quickly, so the web page, IR and LEDs all stay responsive.
// ============================================================================

// Restart after a firmware update, or restart Wi-Fi after a password change
// (this disconnects phones; they rejoin with the new password).
void serviceDelayedActions(uint32_t now) {
  if (rebootPending && (int32_t)(now - rebootAt) >= 0) {
    ESP.restart();
  }
  if (apRestartPending && (int32_t)(now - apRestartAt) >= 0) {
    apRestartPending = false;
    WiFi.softAP(apSsid.c_str(), apPass.c_str());
  }
}

// Turn the Wi-Fi radio off once the device has been running for
// WIFI_OFF_AFTER_MS. It stays off until the next power-up. Waits if a firmware
// upload or a Wi-Fi restart is in progress so those aren't cut off.
void serviceWifiTimeout(uint32_t now) {
  if (wifiOff || WIFI_OFF_AFTER_MS == 0 || now < WIFI_OFF_AFTER_MS) return;
  if (Update.isRunning() || rebootPending || apRestartPending) return;
  wifiOff = true;
  server.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  Serial.println("Wi-Fi turned off (power-cycle to turn it back on)");
}

// Check for an IR code and trigger if it's allowed.
// Ignored when: the code is corrupt or unknown, it's a "button held" repeat,
// the relay is still holding (lockout), it's outside the schedule, or the
// address doesn't match the IR mode.
void serviceIr(uint32_t now) {
  if (!IrReceiver.decode()) return;
  auto &d = IrReceiver.decodedIRData;

  bool valid  = !(d.flags & IRDATA_FLAGS_WAS_OVERFLOW) && d.protocol != UNKNOWN;
  bool repeat = d.flags & IRDATA_FLAGS_IS_REPEAT;

  if (valid && !repeat) {
    if (relayClosed) {
      Serial.println("locked out (relay hold in progress)");
    } else if (!scheduleActive) {
      Serial.println("ignored (outside schedule)");
    } else {
      bool match = irMatches(d.address);

      // Remember it for "Last used" on the page
      haveLast  = true;
      lastProto = String(getProtocolString(d.protocol));
      lastAddr  = d.address;
      lastCmd   = d.command;
      lastMs    = now;
      lastTrig  = match;

      if (match) {
        trigger();
        recordTrigger();
        Serial.printf("TRIGGERED  Proto: %s  Addr: 0x%04X  Cmd: 0x%04X  Raw: 0x%08lX  Bits: %u\n",
                      lastProto.c_str(), d.address, d.command,
                      (unsigned long)d.decodedRawData, (unsigned)d.numberOfBits);
      } else {
        Serial.printf("ignored    Proto: %s  Addr: 0x%04X  Cmd: 0x%04X\n",
                      lastProto.c_str(), d.address, d.command);
      }
    }
  }
  IrReceiver.resume();   // ready for the next code
}

// Open the relay once the hold time is up. This also ends the lockout and
// the trigger effect, and the idle effect resumes right away.
void serviceRelay(uint32_t now) {
  if (relayClosed && now - relayClosedAt >= cfg.holdMs) {
    setRelay(false);
    relayClosed = false;
    lastIdleFrame = 0;
    resetFx();
  }
}

// Draw the next LED frame: dark outside the schedule, the trigger effect
// while the relay is closed, otherwise the idle effect.
void serviceLeds(uint32_t now) {
  if (!scheduleActive) {
    if (!ledsDark) {
      ring.clear();
      ring.show();
      ledsDark = true;
    }
    return;
  }

  if (ledsDark) {               // just came back into the schedule
    ledsDark = false;
    lastIdleFrame = 0;
    lastStep = 0;
    resetFx();
  }

  if (relayClosed) {
    if (now - lastStep >= cfg.stepMs) {
      lastStep = now;
      tickTrigger();
    }
  } else if (now - lastIdleFrame >= idlePeriod()) {
    lastIdleFrame = now;
    drawIdle(now);
  }
}

void loop() {
  if (!wifiOff) {
    dns.processNextRequest();   // captive portal
    server.handleClient();      // settings page
  }
  uint32_t now = millis();

  serviceDelayedActions(now);
  serviceWifiTimeout(now);

  // Clock, schedule and daily count, once per second
  if (now - lastTick >= 1000) {
    lastTick = now;
    tickClock();
  }

  serviceIr(now);

  now = millis();               // fresh time after any IR work
  serviceRelay(now);
  serviceLeds(now);
}
