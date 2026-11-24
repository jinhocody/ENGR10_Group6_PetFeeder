/*
  Pet Feeder - Arduino Uno R3

  Every feeding interval the feeder:
    1. turns the rotary disk (servo 1) half a turn at a time; each half turn
       carries one scoop of food from the hopper down onto the weighing tray,
    2. weighs the tray after each scoop until the portion target is reached,
    3. lifts the tray (servo 2) so the food slides out of the feeder.

  Controls on the home screen
    SELECT : open settings (interval -> portion -> save)
    UP     : feed now
    DOWN   : zero (tare) the scale - do this with the tray empty
  In settings, UP/DOWN change the value (hold to repeat) and SELECT moves on.
  While feeding, hold SELECT to cancel.

  Hardware in this version
    - 16x2 LCD with 16 pins (parallel, no I2C board), 4-bit wiring
    - 3-pin button modules (GND / OUT / VCC)

  Libraries: "LiquidCrystal" (built in), "HX711" (Rob Tillaart), "Servo".
*/

#include <LiquidCrystal.h>
#include <Servo.h>
#include <HX711.h>
#include <EEPROM.h>

// ===================== Types =====================
// All types are defined here, before the first function. Plain enums (no
// ": uint8_t") on purpose: the Arduino IDE 1.8.x code scanner misreads typed
// enums and then places its auto-generated prototypes above them.
enum BtnEvent { EV_NONE, EV_PRESS, EV_REPEAT };

struct Button {
  uint8_t pin;
  uint8_t idleLevel;   // pin reading when NOT pressed, measured at power-up
  bool lastRaw;
  bool pressed;
  unsigned long changedAt;
  unsigned long pressedAt;
  unsigned long lastRepeat;
};

struct Settings {
  uint16_t magic;
  uint16_t intervalMin;
  uint16_t portionG;
};

enum Mode { MODE_HOME, MODE_SET_INTERVAL, MODE_SET_PORTION };

// ===================== Function prototypes =====================
// Every function is declared here by hand. The Arduino IDE 1.8.x skips its own
// auto-generated prototype for any function that is already declared, and its
// generated ones can land above the #includes and types, causing errors such
// as "variable or field 'sweepTo' declared void". Add new functions here too.
void loadSettings();
void setupButton(Button &b);
bool isDown(Button &b);
BtnEvent readButton(Button &b);
void resyncButton(Button &b);
void resyncButtons();
void lcdLine(uint8_t row, const char *text);
void lcdShow(const char *top, const char *bottom);
void sweepTo(Servo &s, int &current, int target);
bool readGrams(float &out, uint8_t samples);
bool tareScale();
unsigned long intervalMs();
void scaleFailed();
void runFeeding();
void drawHome();
void drawSetInterval();
void drawSetPortion();
uint16_t changeInterval(uint16_t v, bool up);
uint16_t changePortion(uint16_t v, bool up);
void finishSettings();
void runDemoFeeding();
void drawDemo();

// ===================== Demo mode =====================
// true  = the servos run by themselves on a timer, so you can watch them work
//         without pressing buttons or having a working scale (good for the
//         simulator and for testing the mechanism).
// false = normal feeder: buttons, scale and the saved feeding schedule.
const bool DEMO_MODE = true;
const unsigned long DEMO_INTERVAL_MS = 10000;  // wait between demo feedings (10 s)
const uint8_t DEMO_SCOOPS = 3;                 // disk half-turns per demo feeding

// ===================== Pins =====================
const uint8_t PIN_BTN_SELECT = 2;
const uint8_t PIN_BTN_UP     = 3;
const uint8_t PIN_BTN_DOWN   = 4;
const uint8_t PIN_HX711_DOUT = 5;
const uint8_t PIN_HX711_SCK  = 6;
const uint8_t PIN_SERVO_DISK = 9;
const uint8_t PIN_SERVO_TRAY = 10;
// 16-pin LCD in 4-bit mode (LCD pins D0-D3 stay unconnected)
const uint8_t PIN_LCD_RS = 12;
const uint8_t PIN_LCD_E  = 11;
const uint8_t PIN_LCD_D4 = 7;
const uint8_t PIN_LCD_D5 = 8;
const uint8_t PIN_LCD_D6 = A0;   // analog pins work as normal digital pins
const uint8_t PIN_LCD_D7 = A1;

// ============ Hardware settings - tune these ============
const float   SCALE_FACTOR = 420.0;  // get the real value from the calibrate_scale sketch

const int DISK_POS_A  = 0;     // disk angle with scoop 1 under the hopper
const int DISK_POS_B  = 180;   // half a turn later: scoop 2 under the hopper
const int TRAY_DOWN   = 0;     // tray-lift servo angle: tray down, weighing position
const int TRAY_UP     = 90;    // tray-lift servo angle: tray lifted, food slides out
const uint8_t SWEEP_STEP_MS = 4;  // ms per degree of servo travel; larger = slower, gentler

// ============ Feeding behaviour ============
const unsigned long SETTLE_MS    = 800;   // wait for food to land before weighing
const unsigned long TRAY_UP_MS   = 2000;  // how long the tray stays lifted
const uint8_t MAX_SCOOPS         = 40;    // safety cap per feeding
const uint8_t MAX_EMPTY_SCOOPS   = 3;     // this many empty scoops in a row = hopper empty
const float   MIN_SCOOP_G        = 1.0;   // a scoop adding less than this counts as empty

// ============ Settings limits ============
const uint16_t INTERVAL_MIN_MIN = 1;      // minutes
const uint16_t INTERVAL_MAX_MIN = 1440;   // 24 hours
const uint16_t PORTION_MIN_G    = 5;
const uint16_t PORTION_MAX_G    = 500;
const uint16_t PORTION_STEP_G   = 5;
const unsigned long MENU_TIMEOUT_MS = 15000;

// ============ Button timing ============
const unsigned long DEBOUNCE_MS     = 30;
const unsigned long REPEAT_DELAY_MS = 500;
const unsigned long REPEAT_RATE_MS  = 150;

// ===================== Settings (kept in EEPROM) =====================
const uint16_t SETTINGS_MAGIC = 0xFEED;
Settings settings;

void loadSettings() {
  EEPROM.get(0, settings);
  bool valid = settings.magic == SETTINGS_MAGIC &&
               settings.intervalMin >= INTERVAL_MIN_MIN && settings.intervalMin <= INTERVAL_MAX_MIN &&
               settings.portionG >= PORTION_MIN_G && settings.portionG <= PORTION_MAX_G;
  if (!valid) {
    settings = {SETTINGS_MAGIC, 480, 50};  // defaults: every 8 hours, 50 g
  }
}

// ===================== Buttons =====================
Button btnSelect = {PIN_BTN_SELECT, HIGH, false, false, 0, 0, 0};
Button btnUp     = {PIN_BTN_UP,     HIGH, false, false, 0, 0, 0};
Button btnDown   = {PIN_BTN_DOWN,   HIGH, false, false, 0, 0, 0};

// Button modules come in two kinds: OUT goes LOW when pressed, or OUT goes
// HIGH when pressed. setupButton() reads the pin at power-up (nobody is
// pressing yet) and remembers that as "not pressed", so either kind works.
void setupButton(Button &b) {
  pinMode(b.pin, INPUT);   // the module has its own resistor
  b.idleLevel = digitalRead(b.pin);
}

bool isDown(Button &b) {
  return digitalRead(b.pin) != b.idleLevel;
}

BtnEvent readButton(Button &b) {
  bool raw = isDown(b);
  unsigned long now = millis();
  if (raw != b.lastRaw) {
    b.lastRaw = raw;
    b.changedAt = now;
  }
  if (now - b.changedAt < DEBOUNCE_MS) return EV_NONE;
  if (raw != b.pressed) {
    b.pressed = raw;
    if (raw) {
      b.pressedAt = now;
      b.lastRepeat = now;
      return EV_PRESS;
    }
    return EV_NONE;
  }
  if (b.pressed && now - b.pressedAt > REPEAT_DELAY_MS && now - b.lastRepeat > REPEAT_RATE_MS) {
    b.lastRepeat = now;
    return EV_REPEAT;
  }
  return EV_NONE;
}

// After a long blocking action, accept the current button state as-is so a
// button still being held does not count as a fresh press.
void resyncButton(Button &b) {
  bool raw = isDown(b);
  b.lastRaw = raw;
  b.pressed = raw;
  b.changedAt = b.pressedAt = b.lastRepeat = millis();
}

void resyncButtons() {
  resyncButton(btnSelect);
  resyncButton(btnUp);
  resyncButton(btnDown);
}

// ===================== Hardware objects & state =====================
LiquidCrystal lcd(PIN_LCD_RS, PIN_LCD_E, PIN_LCD_D4, PIN_LCD_D5, PIN_LCD_D6, PIN_LCD_D7);
HX711 scale;
Servo diskServo;
Servo trayServo;
int diskAngle = DISK_POS_A;
int trayAngle = TRAY_DOWN;

Mode mode = MODE_HOME;

unsigned long lastFeedAt  = 0;
unsigned long lastInputAt = 0;
unsigned long lastLcdAt   = 0;
float liveG    = 0;
bool  scaleOk  = false;
bool  lowFood  = false;

// ===================== Helpers =====================
void lcdLine(uint8_t row, const char *text) {
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16s", text);  // pad so old characters are overwritten
  lcd.setCursor(0, row);
  lcd.print(buf);
}

void lcdShow(const char *top, const char *bottom) {
  lcdLine(0, top);
  lcdLine(1, bottom);
}

// Move a servo one degree at a time so food is not flung around and the
// servo does not draw a big current spike.
void sweepTo(Servo &s, int &current, int target) {
  while (current != target) {
    current += (target > current) ? 1 : -1;
    s.write(current);
    delay(SWEEP_STEP_MS);
  }
}

bool readGrams(float &out, uint8_t samples) {
  float sum = 0;
  for (uint8_t i = 0; i < samples; i++) {
    if (!scale.wait_ready_timeout(500)) return false;
    sum += scale.get_units(1);
  }
  out = sum / samples;
  return true;
}

bool tareScale() {
  if (!scale.wait_ready_timeout(1000)) return false;
  scale.tare(15);
  liveG = 0;
  return true;
}

unsigned long intervalMs() {
  return (unsigned long)settings.intervalMin * 60000UL;
}

void scaleFailed() {
  scaleOk = false;
  lcdShow("Scale error", "Check HX711");
  delay(2000);
}

// ===================== Feeding =====================
void runFeeding() {
  if (!scaleOk) {
    lcdShow("Scale error", "Feeding skipped");
    delay(2000);
    return;
  }

  lcdShow("Feeding...", "Weighing tray");
  float startG;
  if (!readGrams(startG, 5)) { scaleFailed(); return; }

  // Only food added during this feeding counts, so crumbs left on the tray
  // or slow scale drift do not change the portion.
  float dispensedG = 0;
  uint8_t scoops = 0;
  uint8_t emptyStreak = 0;
  bool cancelled = false;
  char line[17];

  while (scoops < MAX_SCOOPS) {
    float remaining = settings.portionG - dispensedG;
    if (remaining <= 0) break;
    // Stop early when the next scoop would overshoot by more than it would fill.
    if (scoops > 0 && remaining < (dispensedG / scoops) / 2) break;

    sweepTo(diskServo, diskAngle, diskAngle == DISK_POS_A ? DISK_POS_B : DISK_POS_A);
    scoops++;
    delay(SETTLE_MS);

    float nowG;
    if (!readGrams(nowG, 5)) { scaleFailed(); resyncButtons(); return; }
    float added = (nowG - startG) - dispensedG;
    dispensedG = nowG - startG;
    emptyStreak = (added < MIN_SCOOP_G) ? emptyStreak + 1 : 0;

    snprintf(line, sizeof(line), "Scoop %u", scoops);
    lcdLine(0, line);
    snprintf(line, sizeof(line), "%d / %u g", (int)lround(dispensedG), settings.portionG);
    lcdLine(1, line);

    if (emptyStreak >= MAX_EMPTY_SCOOPS) break;
    if (isDown(btnSelect)) { cancelled = true; break; }
  }

  if (cancelled) {
    lcdShow("Cancelled", "Tray not emptied");
    delay(1500);
    resyncButtons();
    return;
  }

  lowFood = emptyStreak >= MAX_EMPTY_SCOOPS ||
            (scoops >= MAX_SCOOPS && dispensedG < settings.portionG * 0.9);

  if (dispensedG >= MIN_SCOOP_G) {
    snprintf(line, sizeof(line), "Serving %d g", (int)lround(dispensedG));
    lcdShow(line, lowFood ? "Hopper low!" : "");
    sweepTo(trayServo, trayAngle, TRAY_UP);
    delay(TRAY_UP_MS);
    sweepTo(trayServo, trayAngle, TRAY_DOWN);
  } else {
    lowFood = true;
    lcdShow("No food came out", "Refill hopper");
  }
  delay(1500);
  resyncButtons();
}

// Demo feeding: the same servo motions as a real feeding, but a fixed number
// of scoops instead of weighing, so it runs without buttons or a scale.
void runDemoFeeding() {
  char line[17];
  for (uint8_t i = 1; i <= DEMO_SCOOPS; i++) {
    snprintf(line, sizeof(line), "Scoop %u of %u", i, DEMO_SCOOPS);
    lcdShow("DEMO: dispense", line);
    sweepTo(diskServo, diskAngle, diskAngle == DISK_POS_A ? DISK_POS_B : DISK_POS_A);
    delay(SETTLE_MS);
  }
  lcdShow("DEMO: release", "Lifting tray");
  sweepTo(trayServo, trayAngle, TRAY_UP);
  delay(TRAY_UP_MS);
  sweepTo(trayServo, trayAngle, TRAY_DOWN);
  lcdShow("DEMO: done", "");
  delay(1000);
}

void drawDemo() {
  char line[17];
  unsigned long elapsed = millis() - lastFeedAt;
  unsigned long left = elapsed >= DEMO_INTERVAL_MS ? 0 : (DEMO_INTERVAL_MS - elapsed + 999) / 1000;
  snprintf(line, sizeof(line), "Next in %lu s", left);
  lcdShow("DEMO MODE", line);
}

// ===================== Screens =====================
void drawHome() {
  char line[17];
  if (scaleOk) {
    snprintf(line, sizeof(line), "Tray %4dg /%3dg", (int)lround(liveG), settings.portionG);
  } else {
    snprintf(line, sizeof(line), "Scale error");
  }
  lcdLine(0, line);

  unsigned long elapsed = millis() - lastFeedAt;
  unsigned long left = elapsed >= intervalMs() ? 0 : (intervalMs() - elapsed) / 1000;
  if (lowFood && (millis() / 2000) % 2) {
    snprintf(line, sizeof(line), "! Refill hopper");
  } else {
    snprintf(line, sizeof(line), "Next in %02u:%02u:%02u",
             (unsigned)(left / 3600), (unsigned)(left / 60 % 60), (unsigned)(left % 60));
  }
  lcdLine(1, line);
}

void drawSetInterval() {
  char line[17];
  snprintf(line, sizeof(line), "Every %uh %02um", settings.intervalMin / 60, settings.intervalMin % 60);
  lcdShow("Feed interval", line);
}

void drawSetPortion() {
  char line[17];
  snprintf(line, sizeof(line), "%u g per meal", settings.portionG);
  lcdShow("Portion size", line);
}

// 1-minute steps under 10 min, 5-minute steps under 1 h, 30-minute steps above.
uint16_t changeInterval(uint16_t v, bool up) {
  if (up) {
    uint16_t step = v < 10 ? 1 : v < 60 ? 5 : 30;
    return min((uint16_t)(v + step), INTERVAL_MAX_MIN);
  }
  uint16_t step = v <= 10 ? 1 : v <= 60 ? 5 : 30;
  return v > INTERVAL_MIN_MIN + step ? v - step : INTERVAL_MIN_MIN;
}

uint16_t changePortion(uint16_t v, bool up) {
  if (up) return min((uint16_t)(v + PORTION_STEP_G), PORTION_MAX_G);
  return v > PORTION_MIN_G + PORTION_STEP_G ? v - PORTION_STEP_G : PORTION_MIN_G;
}

void finishSettings() {
  Settings saved;
  EEPROM.get(0, saved);
  if (saved.magic != SETTINGS_MAGIC || saved.intervalMin != settings.intervalMin) {
    lastFeedAt = millis();  // new interval: restart the countdown from now
  }
  EEPROM.put(0, settings);  // put() only rewrites bytes that changed
  lcdShow("Saved", "");
  delay(800);
  mode = MODE_HOME;
  resyncButtons();
}

// ===================== Setup & loop =====================
void setup() {
  // Do not hold any button while the Arduino powers up or resets.
  setupButton(btnSelect);
  setupButton(btnUp);
  setupButton(btnDown);

  lcd.begin(16, 2);
  lcdShow("Pet Feeder", "Starting...");

  // Set the angle before attaching so the servos do not jump at power-up.
  diskServo.write(DISK_POS_A);
  diskServo.attach(PIN_SERVO_DISK);
  trayServo.write(TRAY_DOWN);
  trayServo.attach(PIN_SERVO_TRAY);

  scale.begin(PIN_HX711_DOUT, PIN_HX711_SCK);
  scale.set_scale(SCALE_FACTOR);
  lcdShow("Pet Feeder", "Zeroing scale");
  scaleOk = tareScale();
  if (!scaleOk && !DEMO_MODE) {  // demo mode does not need the scale
    lcdShow("Scale error", "Check HX711");
    delay(2000);
  }

  loadSettings();
  lastFeedAt = lastInputAt = millis();  // first feeding one interval after power-up
  resyncButtons();
}

void loop() {
  if (DEMO_MODE) {
    if (millis() - lastFeedAt >= DEMO_INTERVAL_MS) {
      runDemoFeeding();
      lastFeedAt = millis();
    }
    if (millis() - lastLcdAt >= 250) {
      lastLcdAt = millis();
      drawDemo();
    }
    return;  // skip buttons, scale and the normal schedule
  }

  unsigned long now = millis();

  // Live weight for the home screen: non-blocking and lightly smoothed.
  if (scaleOk && scale.is_ready()) {
    liveG = liveG * 0.7 + scale.get_units(1) * 0.3;
  }

  BtnEvent sel  = readButton(btnSelect);
  BtnEvent up   = readButton(btnUp);
  BtnEvent down = readButton(btnDown);
  if (sel || up || down) lastInputAt = now;

  switch (mode) {
    case MODE_HOME:
      if (sel == EV_PRESS) {
        mode = MODE_SET_INTERVAL;
      } else if (up == EV_PRESS) {
        runFeeding();
        lastFeedAt = millis();
      } else if (down == EV_PRESS) {
        lcdShow("Zeroing scale", "");
        scaleOk = tareScale();
        lcdShow(scaleOk ? "Scale zeroed" : "Scale error", "");
        delay(1000);
        resyncButtons();
      } else if (now - lastFeedAt >= intervalMs()) {
        runFeeding();
        lastFeedAt = millis();
      }
      break;

    case MODE_SET_INTERVAL:
      if (up)   settings.intervalMin = changeInterval(settings.intervalMin, true);
      if (down) settings.intervalMin = changeInterval(settings.intervalMin, false);
      if (sel == EV_PRESS) mode = MODE_SET_PORTION;
      break;

    case MODE_SET_PORTION:
      if (up)   settings.portionG = changePortion(settings.portionG, true);
      if (down) settings.portionG = changePortion(settings.portionG, false);
      if (sel == EV_PRESS) finishSettings();
      break;
  }

  if (mode != MODE_HOME && millis() - lastInputAt > MENU_TIMEOUT_MS) finishSettings();

  // Redraw at once after a button press, otherwise 4 times a second.
  if (sel || up || down || millis() - lastLcdAt >= 250) {
    lastLcdAt = millis();
    if (mode == MODE_HOME) drawHome();
    else if (mode == MODE_SET_INTERVAL) drawSetInterval();
    else drawSetPortion();
  }
}
