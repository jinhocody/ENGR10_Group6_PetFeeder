/*
  Pet Feeder (simple version) - Arduino Uno R3

  Every <interval> the disk drops food onto the weighing tray, one scoop at a
  time, until the tray holds <portion> grams. Then the tray lifts to dump it.

  No error handling: if the hopper is empty or the scale is unplugged, the disk
  keeps turning. Unplug the Arduino to stop it.

  Hardware
    16x2 LCD (16-pin)            RS D12, E D11, D4 D7, D5 D8, D6 A0, D7 A1, RW GND
    HX711 + load cell (in tray)  DT D5, SCK D6
    Servo 1 rotary disk          D9
    Servo 2 tray lift            D10
    Buttons SELECT/UP/DOWN       D2/D3/D4 = OUT of 3-pin button modules (VCC 5V, GND GND)
                                 Don't hold a button while the Arduino starts.

  Controls
    Home      SELECT = settings   UP = feed now   DOWN = zero scale
    Interval  SELECT = next       UP/DOWN = change
    Portion   SELECT = save       UP/DOWN = +/-5 g
*/

#include <LiquidCrystal.h>
#include <Servo.h>
#include <HX711.h>
#include <EEPROM.h>

// ---------- Pins ----------
const int PIN_BTN_SELECT = 2, PIN_BTN_UP = 3, PIN_BTN_DOWN = 4;
const int PIN_HX_DT = 5, PIN_HX_SCK = 6;
const int PIN_SERVO_DISK = 9, PIN_SERVO_TRAY = 10;

// ---------- Tune these ----------
const float SCALE_FACTOR = 420.0;  // from the calibrate_scale sketch // what if it is 10kg load cell?
const int DISK_A = 0;              // scoop 1 under hopper
const int DISK_B = 180;            // scoop 2 under hopper
const int TRAY_DOWN = 0;           // weighing position
const int TRAY_UP = 90;            // dump position

const unsigned long SCOOP_WAIT_MS = 1500;  // disk move + food settles
const unsigned long TRAY_UP_MS = 2000;     // how long the tray stays lifted

// ---------- Function prototypes (Arduino IDE 1.8 quirk) ----------
bool buttonPressed(int pin);
void lcdShow(const char *l1, const char *l2);
void feed();
void drawHome();
void runSettings();

// ---------- Globals ----------
LiquidCrystal lcd(12, 11, 7, 8, A0, A1);  // RS, E, D4, D5, D6, D7
HX711 scale;
Servo diskServo, trayServo;

int diskAngle = DISK_A;
int intervalMin = 8 * 60;   // saved at EEPROM address 0
int portionG = 50;          // saved at EEPROM address 2
unsigned long lastFeedAt = 0;

// Pin level of each button when it is NOT pressed, read once at power-up.
// Some button modules pull OUT LOW when pressed, others pull it HIGH, so the
// code learns which kind it has instead of assuming one. Index = pin number.
int idleLevel[5];

// True once per press. Waits for release so one press = one action.
bool buttonPressed(int pin) {
  if (digitalRead(pin) == idleLevel[pin]) return false; // same as idle = not pressed
  delay(20);
  while (digitalRead(pin) != idleLevel[pin]) {}         // wait until the button is released
  delay(20);
  return true;                                          // one full press-and-release happened
}

// Writes two 16-character lines to the LCD.
void lcdShow(const char *l1, const char *l2) { // explain this function line by line what each function does
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16s", l1);
  lcd.setCursor(0, 0);
  lcd.print(buf);
  snprintf(buf, sizeof(buf), "%-16s", l2);
  lcd.setCursor(0, 1);
  lcd.print(buf);
}

// Scoops until the tray has portionG more grams, then dumps it.
void feed() {
  char line[17];
  float start = scale.get_units(5);  // leftover food doesn't count
  float added = 0;

  // scoop until the the load cell reads portionG more grams than it did at the start
  while (added < portionG) { 
    diskAngle = (diskAngle == DISK_A) ? DISK_B : DISK_A;
    diskServo.write(diskAngle);
    delay(SCOOP_WAIT_MS);
    added = scale.get_units(5) - start;

    snprintf(line, sizeof(line), "%d / %d g", (int)added, portionG); 
    lcdShow("Feeding", line);
  }

  lcdShow("Serving", line);
  trayServo.write(TRAY_UP);
  delay(TRAY_UP_MS);
  trayServo.write(TRAY_DOWN);

  lastFeedAt = millis(); 
}

// Line 1: countdown to next feed. Line 2: tray weight and portion.
void drawHome() {
  char l1[17], l2[17];
  unsigned long left = (intervalMin * 60000UL - (millis() - lastFeedAt)) / 1000;
  snprintf(l1, sizeof(l1), "Next %02lu:%02lu:%02lu", left / 3600, (left / 60) % 60, left % 60);
  snprintf(l2, sizeof(l2), "Tray %dg Set %dg", (int)scale.get_units(1), portionG);
  lcdShow(l1, l2);
}

// Interval screen, then portion screen, then save to EEPROM.
void runSettings() {
  char line[17];

  // Interval: 1-min steps up to 1 h, then 15-min steps up to 24 h
  while (!buttonPressed(PIN_BTN_SELECT)) {
    int step = (intervalMin >= 60) ? 15 : 1;
    if (buttonPressed(PIN_BTN_UP)) intervalMin += step;
    if (buttonPressed(PIN_BTN_DOWN)) intervalMin -= (intervalMin > 60) ? 15 : 1;
    intervalMin = constrain(intervalMin, 1, 24 * 60);

    if (intervalMin < 60) snprintf(line, sizeof(line), "Every %d min", intervalMin);
    else if (intervalMin % 60 == 0) snprintf(line, sizeof(line), "Every %d h", intervalMin / 60);
    else snprintf(line, sizeof(line), "Every %dh %dm", intervalMin / 60, intervalMin % 60);
    lcdShow("Feed interval", line);
  }

  // Portion: 5-200 g
  while (!buttonPressed(PIN_BTN_SELECT)) {
    if (buttonPressed(PIN_BTN_UP)) portionG += 5;
    if (buttonPressed(PIN_BTN_DOWN)) portionG -= 5;
    portionG = constrain(portionG, 5, 200);
    snprintf(line, sizeof(line), "%d g", portionG);
    lcdShow("Portion size", line);
  }

  EEPROM.put(0, intervalMin);
  EEPROM.put(2, portionG);
  lastFeedAt = millis();  // countdown restarts with the new interval
  lcdShow("Saved", "");
  delay(800);
}

void setup() {
  // Button modules have their own resistor, so plain INPUT (no pull-up).
  pinMode(PIN_BTN_SELECT, INPUT);
  pinMode(PIN_BTN_UP, INPUT);
  pinMode(PIN_BTN_DOWN, INPUT);
  delay(50);  // let the modules' outputs settle after power-up
  idleLevel[PIN_BTN_SELECT] = digitalRead(PIN_BTN_SELECT);
  idleLevel[PIN_BTN_UP]     = digitalRead(PIN_BTN_UP);
  idleLevel[PIN_BTN_DOWN]   = digitalRead(PIN_BTN_DOWN);

  lcd.begin(16, 2);  // start the 16-column, 2-row LCD (backlight is always on via pins A/K)

  diskServo.attach(PIN_SERVO_DISK); 
  diskServo.write(DISK_A);
  trayServo.attach(PIN_SERVO_TRAY);
  trayServo.write(TRAY_DOWN);

  // Load saved settings. A brand-new EEPROM reads -1, so keep the defaults then.
  int savedInterval, savedPortion;
  EEPROM.get(0, savedInterval);
  EEPROM.get(2, savedPortion);
  if (savedInterval > 0) intervalMin = savedInterval; // what is this for?
  if (savedPortion > 0) portionG = savedPortion;

  lcdShow("Pet Feeder", "Zeroing scale");
  scale.begin(PIN_HX_DT, PIN_HX_SCK);
  scale.set_scale(SCALE_FACTOR);
  scale.tare(20);  // tray must be empty at power-up

  lastFeedAt = millis();
}

void loop() {
  if (buttonPressed(PIN_BTN_SELECT)) runSettings(); // so it is working when it is false?
  if (buttonPressed(PIN_BTN_UP)) feed();
  if (buttonPressed(PIN_BTN_DOWN)) {
    lcdShow("Zeroing scale", "");
    scale.tare(20);
  }

  if (millis() - lastFeedAt >= intervalMin * 60000UL) feed(); // explain this line

  drawHome();
}
