/*
  Pet Feeder - Arduino Uno R3

  Every <interval> the feeder scoops dry food onto a weighing tray until it
  holds <portion> grams, then lifts the tray to dump the food out.

  Hardware
    16x2 I2C LCD                 SDA A4, SCL A5, VCC 5V, GND
    HX711 + load cell (in tray)  DT D5, SCK D6
    Servo 1 rotary disk          D9   (two scoops, toggles DISK_A <-> DISK_B)
    Servo 2 tray lift            D10  (TRAY_DOWN = weigh, TRAY_UP = dump)
    Buttons SELECT/UP/DOWN       D2/D3/D4, plain buttons to GND (internal pull-ups)

  Controls
    Home      SELECT = settings   UP = feed now   DOWN = zero scale (tray empty!)
    Interval  SELECT = next       UP/DOWN = change
    Portion   SELECT = save       UP/DOWN = +/-5 g
    Feeding   hold SELECT 1 s = cancel
    Settings save and close after 15 s without a press.
*/

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Servo.h>
#include <HX711.h>
#include <EEPROM.h>

// ---------- Pins ----------
// LCD I2C address is found at startup (0x20-0x27 or 0x38-0x3F), so no need to set it.
const uint8_t PIN_HX_DT = 5, PIN_HX_SCK = 6;
const uint8_t PIN_SERVO_DISK = 9, PIN_SERVO_TRAY = 10;
const uint8_t BTN_PIN[3] = {2, 3, 4};
const uint8_t BTN_SELECT = 0, BTN_UP = 1, BTN_DOWN = 2;

// ---------- Tune these ----------
const float SCALE_FACTOR = 420.0;   // from the calibrate_scale sketch
const int DISK_A = 0;               // disk angle, scoop 1 under hopper
const int DISK_B = 180;             // disk angle, scoop 2 under hopper
const int TRAY_DOWN = 0;            // tray-lift angle, weighing position
const int TRAY_UP = 90;             // tray-lift angle, food slides out

// ---------- Feeding rules ----------
const unsigned long DISK_MOVE_MS = 700;   // time for a half turn
const unsigned long SETTLE_MS = 1000;     // let food and scale settle before weighing
const unsigned long TRAY_UP_MS = 2000;    // how long the tray stays lifted
const float EMPTY_SCOOP_G = 2.0;          // a scoop adding less than this counts as empty
const uint8_t EMPTY_SCOOPS_IN_ROW = 3;    // that many empty scoops = hopper empty
const uint8_t MAX_SCOOPS = 20;            // hard cap per feeding

// ---------- Settings limits ----------
const uint16_t TEST_INTERVAL_MIN = 1;
const uint16_t MAX_INTERVAL_MIN = 24 * 60;
const uint16_t PORTION_MIN_G = 5, PORTION_MAX_G = 200, PORTION_STEP_G = 5;
const uint16_t DEFAULT_INTERVAL_MIN = 8 * 60;
const uint16_t DEFAULT_PORTION_G = 50;

// ---------- UI timing ----------
const unsigned long DEBOUNCE_MS = 30;
const unsigned long REPEAT_DELAY_MS = 500, REPEAT_RATE_MS = 150;
const unsigned long CANCEL_HOLD_MS = 1000;
const unsigned long SETTINGS_TIMEOUT_MS = 15000;
const unsigned long HOME_REFRESH_MS = 500;

const uint16_t EEPROM_MAGIC = 0xFEED;

// ---------- Types (plain enums/structs: Arduino IDE 1.8 prototype quirk) ----------
enum Screen { SCREEN_HOME, SCREEN_INTERVAL, SCREEN_PORTION };
enum FeedResult { FEED_DONE, FEED_HOPPER_EMPTY, FEED_CANCELLED, FEED_SCALE_ERROR };

struct Settings {
  uint16_t magic;
  uint16_t intervalMin;
  uint16_t portionG;
};

// ---------- Function prototypes (keep in sync) ----------
void pollButtons();
bool pressed(uint8_t b);
bool cancelHeld();
bool waitOrCancel(unsigned long ms);
void lcdShow(const char *l1, const char *l2);
uint8_t findLcdAddress();
bool readGrams(float &grams);
bool zeroScale();
void sweepTo(Servo &s, int &cur, int target);
void loadSettings();
void saveSettings(); //ask this
uint16_t stepInterval(uint16_t v, bool up);
void formatInterval(char *buf, uint16_t mins);
FeedResult runFeeding();
void feedNow();
void drawHome();// what this is 
void drawSettings();

// ---------- Globals ----------
LiquidCrystal_I2C *lcd;          // created in setup() once the address is known
HX711 scale;
Servo diskServo, trayServo;
int diskAngle = DISK_A, trayAngle = TRAY_DOWN;

Settings cfg;
uint16_t editInterval, editPortion;
Screen screen = SCREEN_HOME;

bool scaleOk = false;
bool hopperEmpty = false;
float trayG = 0;                 // live tray weight for the home screen
unsigned long lastFeedAt = 0;
unsigned long lastInputAt = 0;
unsigned long lastDrawAt = 0;

bool btnRaw[3], btnDown[3];
unsigned long btnChangedAt[3], btnPressedAt[3], btnRepeatAt[3];
uint8_t btnEvents = 0;

// ================= Buttons =================
// Fills btnEvents with presses (and auto-repeats for UP/DOWN while held).
void pollButtons() {
  unsigned long now = millis();
  btnEvents = 0;
  for (uint8_t i = 0; i < 3; i++) {
    bool raw = digitalRead(BTN_PIN[i]) == LOW;
    if (raw != btnRaw[i]) {
      btnRaw[i] = raw;
      btnChangedAt[i] = now;
    } else if (raw != btnDown[i] && now - btnChangedAt[i] >= DEBOUNCE_MS) {
      btnDown[i] = raw;
      if (raw) {
        btnPressedAt[i] = btnRepeatAt[i] = lastInputAt = now;
        btnEvents |= 1 << i;
      }
    } else if (btnDown[i] && i != BTN_SELECT &&
               now - btnPressedAt[i] >= REPEAT_DELAY_MS &&
               now - btnRepeatAt[i] >= REPEAT_RATE_MS) {
      btnRepeatAt[i] = lastInputAt = now;
      btnEvents |= 1 << i;
    }
  }
}

bool pressed(uint8_t b) { return btnEvents & (1 << b); }

bool cancelHeld() {
  pollButtons();
  return btnDown[BTN_SELECT] && millis() - btnPressedAt[BTN_SELECT] >= CANCEL_HOLD_MS;
}

// Waits ms; returns true early if SELECT is held to cancel.
bool waitOrCancel(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    if (cancelHeld()) return true;
  }
  return false;
}

// ================= LCD =================
// Overwrites both rows padded to 16 chars (no clear() = no flicker).
void lcdShow(const char *l1, const char *l2) {
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16s", l1);
  lcd->setCursor(0, 0);
  lcd->print(buf);
  snprintf(buf, sizeof(buf), "%-16s", l2);
  lcd->setCursor(0, 1);
  lcd->print(buf);
}

// Returns the first I2C address that answers in the LCD backpack ranges.
uint8_t findLcdAddress() {
  Wire.begin();
  for (uint8_t a = 0x20; a <= 0x3F; a++) {
    if (a == 0x28) a = 0x38;  // skip 0x28-0x37, not used by LCD backpacks
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) return a;
  }
  return 0x27;  // nothing answered: most common default
}

// ================= Scale =================
// Blocking, averaged read (~0.5 s). Used during feeding.
bool readGrams(float &grams) {
  if (!scale.wait_ready_timeout(1000)) return false;
  grams = scale.get_units(5);
  return true;
}

bool zeroScale() {
  if (!scale.wait_ready_timeout(2000)) return false;
  scale.tare(20);
  return true;
}

// ================= Servos =================
// 1 degree every 10 ms so the tray doesn't fling food.
void sweepTo(Servo &s, int &cur, int target) {
  while (cur != target) {
    cur += (target > cur) ? 1 : -1;
    s.write(cur);
    delay(10);
  }
}

// ================= Settings =================
void loadSettings() {
  EEPROM.get(0, cfg);
  bool valid = cfg.magic == EEPROM_MAGIC &&
               cfg.intervalMin >= TEST_INTERVAL_MIN && cfg.intervalMin <= MAX_INTERVAL_MIN &&
               cfg.portionG >= PORTION_MIN_G && cfg.portionG <= PORTION_MAX_G;
  if (!valid) {
    cfg.magic = EEPROM_MAGIC;
    cfg.intervalMin = DEFAULT_INTERVAL_MIN;
    cfg.portionG = DEFAULT_PORTION_G;
    saveSettings();
  }
}

void saveSettings() { EEPROM.put(0, cfg); }  // put() only writes changed bytes

// Interval steps: 1-min steps up to 1 h, then 15-min steps up to 24 h
// (hold UP/DOWN to scroll fast).
uint16_t stepInterval(uint16_t v, bool up) {
  uint16_t step = (v > 60 || (up && v == 60)) ? 15 : 1;
  if (up) return min((uint16_t)(v + step), MAX_INTERVAL_MIN);
  return max((uint16_t)(v - step), TEST_INTERVAL_MIN);
}

// "Every 45 min", "Every 8 h", "Every 1h 30m"
void formatInterval(char *buf, uint16_t mins) {
  if (mins < 60) snprintf(buf, 17, "Every %u min", mins);
  else if (mins % 60 == 0) snprintf(buf, 17, "Every %u h", mins / 60);
  else snprintf(buf, 17, "Every %uh %um", mins / 60, mins % 60);
}

// ================= Feeding =================
FeedResult runFeeding() {
  char l1[17], l2[17];
  float base, last, now;

  lcdShow("Feeding", "Weighing tray");
  sweepTo(trayServo, trayAngle, TRAY_DOWN);
  if (waitOrCancel(SETTLE_MS)) return FEED_CANCELLED;
  if (!readGrams(base)) return FEED_SCALE_ERROR;
  last = base;  // leftovers already on the tray are not counted

  float target = cfg.portionG;
  float added = 0, scoopSum = 0;
  uint8_t scoops = 0, goodScoops = 0, emptyRow = 0;
  bool empty = false;

  while (added < target && scoops < MAX_SCOOPS) {
    // Stop if an average scoop would overshoot by more than it fills.
    if (goodScoops > 0) {
      float avg = scoopSum / goodScoops;
      float shortBy = target - added;
      if (avg - shortBy > shortBy) break;
    }

    snprintf(l1, sizeof(l1), "Feeding %d/%ug", (int)added, cfg.portionG);
    snprintf(l2, sizeof(l2), "Scoop %u", scoops + 1);
    lcdShow(l1, l2);

    diskAngle = (diskAngle == DISK_A) ? DISK_B : DISK_A;
    diskServo.write(diskAngle);
    scoops++;
    if (waitOrCancel(DISK_MOVE_MS + SETTLE_MS)) return FEED_CANCELLED;
    if (!readGrams(now)) return FEED_SCALE_ERROR;

    float delta = now - last;
    last = now;
    added = now - base;
    Serial.print(F("scoop ")); Serial.print(scoops);
    Serial.print(F(" +")); Serial.print(delta, 1);
    Serial.print(F(" g, total ")); Serial.println(added, 1);

    if (delta < EMPTY_SCOOP_G) {
      if (++emptyRow >= EMPTY_SCOOPS_IN_ROW) { empty = true; break; }
    } else {
      emptyRow = 0;
      scoopSum += delta;
      goodScoops++;
    }
  }

  snprintf(l1, sizeof(l1), "Serving %dg", (int)added);
  lcdShow(l1, "Lifting tray");
  sweepTo(trayServo, trayAngle, TRAY_UP);
  bool cancelled = waitOrCancel(TRAY_UP_MS);
  sweepTo(trayServo, trayAngle, TRAY_DOWN);
  if (cancelled) return FEED_CANCELLED;
  return empty ? FEED_HOPPER_EMPTY : FEED_DONE;
}

void feedNow() {
  if (!scaleOk) {
    lcdShow("Scale error", "Not feeding");
    delay(1500);
    lastFeedAt = millis();  // don't retry every loop
    lastDrawAt = 0;
    return;
  }
  FeedResult r = runFeeding();
  lastFeedAt = millis();
  switch (r) {
    case FEED_DONE:         hopperEmpty = false; lcdShow("Done", ""); break;
    case FEED_HOPPER_EMPTY: hopperEmpty = true;  lcdShow("Hopper empty!", "Refill it"); break;
    case FEED_CANCELLED:    sweepTo(trayServo, trayAngle, TRAY_DOWN); lcdShow("Cancelled", ""); break;
    case FEED_SCALE_ERROR:  scaleOk = false; lcdShow("Scale error", "Check HX711"); break;
  }
  delay(1500);
  lastDrawAt = 0;
}

// ================= Screens =================
void drawHome() {
  char l1[17], l2[17];
  unsigned long intervalMs = (unsigned long)cfg.intervalMin * 60000UL;
  unsigned long elapsed = millis() - lastFeedAt;
  unsigned long left = (elapsed >= intervalMs) ? 0 : (intervalMs - elapsed + 999) / 1000;
  snprintf(l1, sizeof(l1), "Next %02lu:%02lu:%02lu", left / 3600, (left / 60) % 60, left % 60);

  if (!scaleOk) snprintf(l2, sizeof(l2), "Scale error!");
  else if (hopperEmpty) snprintf(l2, sizeof(l2), "! Refill hopper");
  else snprintf(l2, sizeof(l2), "Tray %dg Set %ug", (int)trayG, cfg.portionG);
  lcdShow(l1, l2);
}

void drawSettings() {
  char l2[17];
  if (screen == SCREEN_INTERVAL) {
    formatInterval(l2, editInterval);
    lcdShow("Feed interval", l2);
  } else {
    snprintf(l2, sizeof(l2), "%u g", editPortion);
    lcdShow("Portion size", l2);
  }
}

// ================= Main =================
void setup() {
  Serial.begin(9600);
  for (uint8_t i = 0; i < 3; i++) pinMode(BTN_PIN[i], INPUT_PULLUP);

  uint8_t lcdAddr = findLcdAddress();
  Serial.print(F("LCD at 0x")); Serial.println(lcdAddr, HEX);
  lcd = new LiquidCrystal_I2C(lcdAddr, 16, 2);
  lcd->init();
  lcd->backlight();
  diskServo.attach(PIN_SERVO_DISK);
  diskServo.write(DISK_A);
  trayServo.attach(PIN_SERVO_TRAY);
  trayServo.write(TRAY_DOWN);

  loadSettings();

  lcdShow("Pet Feeder", "Zeroing scale");
  scale.begin(PIN_HX_DT, PIN_HX_SCK);
  scale.set_scale(SCALE_FACTOR);
  delay(500);
  scaleOk = zeroScale();
  if (!scaleOk) {
    lcdShow("Scale error", "Check HX711");
    delay(2000);
  }
  lastFeedAt = millis();
}

void loop() {
  pollButtons();
  unsigned long now = millis();

  // Non-blocking tray reading: only when the HX711 has a sample ready.
  if (scaleOk && scale.is_ready()) trayG = scale.get_units(1);

  if (screen == SCREEN_HOME) {
    if (pressed(BTN_SELECT)) {
      editInterval = cfg.intervalMin;
      editPortion = cfg.portionG;
      screen = SCREEN_INTERVAL;
      drawSettings();
      return;
    }
    if (pressed(BTN_UP)) { feedNow(); return; }
    if (pressed(BTN_DOWN)) {
      lcdShow("Zeroing scale", "Keep tray empty");
      scaleOk = zeroScale();
      hopperEmpty = false;
      lcdShow(scaleOk ? "Scale zeroed" : "Scale error", "");
      delay(1000);
      lastDrawAt = 0;
    }
    if (now - lastFeedAt >= (unsigned long)cfg.intervalMin * 60000UL) { feedNow(); return; }
    if (lastDrawAt == 0 || now - lastDrawAt >= HOME_REFRESH_MS) {
      drawHome();
      lastDrawAt = now;
    }
    return;
  }

  // Settings screens
  bool changed = false;
  if (pressed(BTN_UP) || pressed(BTN_DOWN)) {
    bool up = pressed(BTN_UP);
    if (screen == SCREEN_INTERVAL) {
      editInterval = stepInterval(editInterval, up);
    } else if (up) {
      editPortion = min((uint16_t)(editPortion + PORTION_STEP_G), PORTION_MAX_G);
    } else {
      editPortion = max((uint16_t)(editPortion - PORTION_STEP_G), PORTION_MIN_G);
    }
    changed = true;
  }

  bool timedOut = now - lastInputAt >= SETTINGS_TIMEOUT_MS;
  if (pressed(BTN_SELECT) && screen == SCREEN_INTERVAL) {
    screen = SCREEN_PORTION;
    changed = true;
  } else if (pressed(BTN_SELECT) || timedOut) {
    if (editInterval != cfg.intervalMin) lastFeedAt = millis();  // new interval starts now
    cfg.intervalMin = editInterval;
    cfg.portionG = editPortion;
    saveSettings();
    lcdShow("Saved", "");
    delay(800);
    screen = SCREEN_HOME;
    lastDrawAt = 0;
    return;
  }
  if (changed) drawSettings();
}
