/*
  Scale calibration for the pet feeder.

  1. Upload this sketch and open the Serial Monitor at 9600 baud.
  2. Empty the bowl, then send any character.
  3. Put something of known weight in the bowl (a phone, a filled water
     bottle, ...), type its weight in grams and send it.
  4. Copy the printed SCALE_FACTOR into pet_feeder.ino, then upload that sketch.
*/

#include <HX711.h>

const uint8_t PIN_HX711_DOUT = 5;
const uint8_t PIN_HX711_SCK  = 6;

HX711 scale;

void waitForInput() {
  while (!Serial.available()) {}
  delay(50);
}

void flushInput() {
  while (Serial.available()) Serial.read();
}

void setup() {
  Serial.begin(9600);
  scale.begin(PIN_HX711_DOUT, PIN_HX711_SCK);
  Serial.println(F("Pet feeder scale calibration"));

  if (!scale.wait_ready_timeout(2000)) {
    Serial.println(F("HX711 not found - check wiring (DT -> D5, SCK -> D6, VCC, GND)."));
    while (true) {}
  }

  Serial.println(F("1) Empty the bowl, then send any key."));
  waitForInput();
  flushInput();
  scale.set_scale(1.0);
  scale.tare(20);

  Serial.println(F("2) Put a known weight in the bowl, type its weight in grams and send."));
  float knownG = 0;
  while (knownG <= 0) {
    waitForInput();
    knownG = Serial.parseFloat();
    flushInput();
    if (knownG <= 0) Serial.println(F("Please type a number of grams, e.g. 250"));
  }

  float factor = scale.get_value(20) / knownG;
  Serial.print(F("SCALE_FACTOR = "));
  Serial.println(factor, 2);
  Serial.println(F("Copy that number into pet_feeder.ino. Live readings follow:"));
  scale.set_scale(factor);
}

void loop() {
  Serial.print(scale.get_units(10), 1);
  Serial.println(F(" g"));
  delay(500);
}
