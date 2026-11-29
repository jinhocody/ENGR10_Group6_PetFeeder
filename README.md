# Pet Feeder (Arduino Uno R3)

Weighs out a portion of dry food on a schedule and then releases it.

## Sketches in this repo

| Folder | What it is |
|---|---|
| `pet_feeder/` | Main sketch, with error handling (scale errors, empty hopper, cancel, 20-scoop cap) |
| `pet_feeder_simple/` | Same feeder with no error handling, fewer functions. Set `LCD_ADDRESS` by hand |
| `pet_feeder_v1/` | The very first version, kept for reference |
| `calibrate_scale/` | Finds `SCALE_FACTOR` for the load cell |

## How it works

The feeder uses two servos:

- **Servo 1 (disk)** turns the rotary disk that measures food out of the hopper.
- **Servo 2 (tray lift)** lifts the weighing tray, which has the weight sensor built in,
  so the food slides out of the machine.

1. **Dispense.** Servo 1 turns the two-scoop rotary disk half a turn (0° ↔ 180°).
   Each half turn carries one scoop from the hopper down onto the weighing tray.
2. **Weigh.** After each scoop the sketch waits 1.5 s, then reads the weight sensor.
   It only counts food added during *this* feeding, so leftovers don't count.
   It keeps scooping until the added weight reaches the portion.
3. **Release.** Servo 2 lifts the tray for 2 s so the food slides out of the machine,
   then lowers it back into weighing position.

**MVP: no safety checks.** An empty hopper or a dead scale makes the disk keep
turning; unplug to stop. There is no cancel button and no scale-error message.

**Tray-lift notes**
- The load cell and HX711 wires move with the tray, so leave them some slack and
  strain relief. A broken load-cell wire is the most likely failure.
- The sketch never weighs while the tray is lifted. Each feeding starts by weighing the
  lowered tray, so a slightly different resting position after a lift doesn't matter.

## Wiring

Put Uno **5V** on the breadboard's red (+) rail and Uno **GND** on the blue (−) rail.

**16x2 I2C LCD** (4 pins on the backpack)

| LCD pin | Uno pin |
|---|---|
| GND | GND |
| VCC | 5V |
| SDA | A4 |
| SCL | A5 |

**Everything else**

| Part | Part pin | Uno pin |
|---|---|---|
| HX711 | DAT / CLK | D5 / D6 |
| | VCC / GND | 5V / GND |
| Load cell → HX711 | red / black / white / green | E+ / E- / A- / A+ (colors vary by maker) |
| SELECT button | one leg | D2 (other leg to GND) |
| UP button | one leg | D3 (other leg to GND) |
| DOWN button | one leg | D4 (other leg to GND) |
| Servo 1 (rotary disk) | signal (orange) | D9 |
| Servo 2 (tray lift) | signal (orange) | D10 |
| each servo | red / brown | 5V / GND (see servo power below) |

Buttons are plain pushbuttons. The sketch uses the Uno's internal pull-ups, so no resistors are needed.

Free pins left for later: D7, D8, D11–D13, A0–A3.

**Servo power:** don't run two servos off the Uno's 5V pin. Under load they brown it
out, and the board resets or the scale reads garbage. Use a separate 5–6 V supply
(≥ 2 A) for the servo red wires, and **connect that supply's GND to the Uno's GND**.

## Software setup

- arduino-cli: `C:\Program Files\Arduino CLI\arduino-cli.exe`
- Board core: `arduino:avr` (Uno). Libraries: LiquidCrystal I2C (Frank de Brabander), HX711 (Rob Tillaart), Servo.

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
3. **LCD lit but blank?** Change `LCD_ADDRESS` from `0x27` to `0x3F`, or turn the
   small contrast screw on the back of the I2C board.

## Controls

| Screen | SELECT | UP | DOWN |
|---|---|---|---|
| Home | open settings | feed now | zero scale (tray empty!) |
| Feed interval | next | +time | −time |
| Portion size | save | +5 g | −5 g |

Feed interval: 1–60 min in 1 min steps, then up to 24 h in 15 min steps (shown like `Every 1h 30m`). Portion: 5–200 g.
Settings are kept through power loss (EEPROM). Defaults: every 8 h, 50 g.

Home screen: `Next 07:59:12` / `Tray 12g Set 50g`.
Settings stay open until you press SELECT twice (interval, then portion).

## Known limits / ideas

- The schedule is a countdown from power-up, so a power cut restarts it. A DS3231
  real-time-clock module (also I2C, shares A4/A5) would allow feeding at set clock times.
- Servo 2 holds the tray down the whole time. If the tray rests on a hard stop when
  lowered, the servo could be detached between feedings to stop servo buzz.

## Progress

- [x] Board core + libraries installed, both sketches compile for the Uno
- [x] pet_feeder.ino rewritten from scratch (2026-11-28) as a stripped-down MVP, plain buttons
- [ ] Wire up hardware, run `calibrate_scale`, set `SCALE_FACTOR`
- [ ] Tune servo angles against the printed disk and the tray lift
- [ ] Full test: short interval (1 min), small portion
