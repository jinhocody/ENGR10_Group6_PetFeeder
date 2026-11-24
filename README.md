# Pet Feeder (Arduino Uno R3)

Weighs out a portion of dry food on a schedule and then releases it.

## How it works

The feeder uses two servos:

- **Servo 1 (disk)** turns the rotary disk that measures food out of the hopper.
- **Servo 2 (tray lift)** lifts the weighing tray, which has the weight sensor built in,
  so the food slides out of the machine.

1. **Dispense.** Servo 1 turns the two-scoop rotary disk half a turn (0° ↔ 180°).
   Each half turn carries one scoop from the hopper down onto the weighing tray.
2. **Weigh.** After each scoop the sketch waits for the food to settle, then reads the
   weight sensor in the tray. It only counts food added during *this* feeding, so
   leftovers on the tray don't throw the portion off. It stops when the next scoop
   would overshoot by more than it would fill.
3. **Release.** Servo 2 lifts the tray for 2 s so the food slides out of the machine,
   then lowers it back into weighing position.

If 3 scoops in a row add almost nothing, the hopper is probably empty. The feeder then
serves whatever made it onto the tray and flashes **! Refill hopper**.

**Tray-lift notes**
- The load cell and HX711 wires move with the tray, so leave them some slack and
  strain relief. A broken load-cell wire is the most likely failure.
- The sketch never weighs while the tray is lifted. Each feeding starts by weighing the
  lowered tray, so a slightly different resting position after a lift doesn't matter.

## Wiring

Put Uno **5V** on the breadboard's red (+) rail and Uno **GND** on the blue (−) rail.

**16x2 LCD (16-pin, parallel, 4-bit mode)** — pin 1 is the end marked VSS.

| LCD pin | Name | Connect to |
|---|---|---|
| 1 | VSS | GND |
| 2 | VDD | 5V |
| 3 | V0 (contrast) | middle leg of a 10 kΩ potentiometer (outer legs to 5V and GND), or a 1–2.2 kΩ resistor to GND |
| 4 | RS | D12 |
| 5 | RW | GND |
| 6 | E | D11 |
| 7–10 | D0–D3 | not connected |
| 11 | D4 | D7 |
| 12 | D5 | D8 |
| 13 | D6 | A0 |
| 14 | D7 | A1 |
| 15 | A (backlight +) | 220 Ω resistor → 5V |
| 16 | K (backlight −) | GND |

**Everything else**

| Part | Part pin | Uno pin |
|---|---|---|
| HX711 | DAT / CLK | D5 / D6 |
| | VCC / GND | 5V / GND |
| Load cell → HX711 | red / black / white / green | E+ / E- / A- / A+ (colors vary by maker) |
| SELECT button module | OUT | D2 |
| UP button module | OUT | D3 |
| DOWN button module | OUT | D4 |
| each button module | VCC / GND | 5V / GND |
| Servo 1 (rotary disk) | signal (orange) | D9 |
| Servo 2 (tray lift) | signal (orange) | D10 |
| each servo | red / brown | 5V / GND (see servo power below) |

The button modules have their own resistor. Some pull OUT LOW when pressed and some
pull it HIGH; the sketch reads each button at power-up and treats that level as "not
pressed", so either kind works. **Don't hold a button while the Arduino starts.**

Free pins left for later: D13, A2–A5.

**Servo power:** don't run two servos off the Uno's 5V pin. Under load they brown it
out, and the board resets or the scale reads garbage. Use a separate 5–6 V supply
(≥ 2 A) for the servo red wires, and **connect that supply's GND to the Uno's GND**.

## Software setup

- arduino-cli: `C:\Program Files\Arduino CLI\arduino-cli.exe`
- Board core: `arduino:avr` (Uno). Libraries: LiquidCrystal (built in), HX711 (Rob Tillaart), Servo.

Compile and upload (change `COM3` to your port; `arduino-cli board list` shows it):

```
arduino-cli compile --fqbn arduino:avr:uno pet_feeder
arduino-cli upload  --fqbn arduino:avr:uno -p COM3 pet_feeder
```

## First-time setup

1. **Calibrate the scale.** Upload `calibrate_scale`, open the serial monitor at 9600 baud
   (`arduino-cli monitor -p COM3 -c baudrate=9600`), and follow the prompts. Copy the
   printed number into `SCALE_FACTOR` in `pet_feeder.ino`.
2. **Tune the servo angles** at the top of `pet_feeder.ino`:
   - `DISK_POS_A` and `DISK_POS_B`: the two angles where a scoop sits exactly under the hopper.
     Cheap SG90s often only reach ~170°.
   - `TRAY_DOWN`: the tray-lift servo angle with the tray **down** (weighing position).
   - `TRAY_UP`: the angle with the tray **lifted** far enough for the food to slide out.
3. **LCD shows nothing, or a row of solid blocks?** That's the contrast (pin V0): turn
   the potentiometer, or try a different resistor value. Solid blocks with no text
   usually means RS, E or D4–D7 is mis-wired.
4. **Demo mode:** `DEMO_MODE = true` at the top of `pet_feeder.ino` makes the servos run
   by themselves every 10 s (3 disk swings, then a tray lift) with no buttons or scale.
   Set it to `false` for the real feeder.

## Controls

| Screen | SELECT | UP | DOWN |
|---|---|---|---|
| Home | open settings | feed now | zero scale (tray empty!) |
| Feed interval | next | +time | −time |
| Portion size | save | +5 g | −5 g |
| While feeding | hold to cancel | | |

Settings are kept through power loss (EEPROM). Defaults: every 8 h, 50 g.
Settings save automatically after 15 s without a button press.

## Known limits / ideas

- The schedule is a countdown from power-up, so a power cut restarts it. A DS3231
  real-time-clock module (also I2C, shares A4/A5) would allow feeding at set clock times.
- Servo 2 holds the tray down the whole time. If the tray rests on a hard stop when
  lowered, the servo could be detached between feedings to stop servo buzz.

## Progress

- [x] Board core + libraries installed, both sketches compile for the Uno
- [ ] Wire up hardware, run `calibrate_scale`, set `SCALE_FACTOR`
- [ ] Tune servo angles against the printed disk and the tray lift
- [ ] Full test: short interval (1 min), small portion
