# AquaFish wiring

Both boards are classic ESP32 dev boards (`esp32dev`). The pin numbers come from
[`include/pins.h`](../include/pins.h): change a pin **there**, then update this file.

Analog sensors must use **ADC1 pins (GPIO32–39)**. ADC2 stops working while WiFi / ESP-NOW is on.

---

## Sensor node

| Sensor | Sensor pin | Goes to | Notes |
|---|---|---|---|
| **DS18B20** temperature | red (VCC) | 3.3V | |
| | black (GND) | GND | |
| | yellow (data) | **GPIO4** | plus a **4.7k resistor from data to 3.3V** (pull-up) |
| **pH** module E-201-C | V+ | 5V (VIN) | the module runs on 5 V |
| | G | GND | |
| | Po | **GPIO32** via divider | Po → **1k** → GPIO32, GPIO32 → **2k** → GND |
| **TDS** Meter V1.0 | red (+) | 3.3V | powered at 3.3 V, so no divider is needed |
| | black (−) | GND | |
| | yellow (A) | **GPIO33** | direct |

---

## Gateway

| Sensor | Sensor pin | Goes to | Notes |
|---|---|---|---|
| **Turbidity** | V | 5V (VIN) | the sensor runs on 5 V |
| | G | GND | |
| | A | **GPIO34** via divider | A → **10k** → GPIO34, GPIO34 → **20k** → GND |
| **Water level** strip | S | **GPIO33** | direct. Mount it so water touches the strip's "reached" point *before* it reaches the turbidity sensor's top part (that part must stay dry) |
| | + | **GPIO27** | powered by a GPIO, only on while reading (stops corrosion) |
| | − | GND | |
| **Servo** feeder | brown (GND) | GND | |
| | red (+) | 5V (VIN) | an SG90 is fine on VIN. A big servo (MG996R) needs its **own 5 V supply**, GND joined to the ESP32 GND |
| | yellow (signal) | **GPIO18** | direct |
| **Stop button** | — | **GPIO0** | nothing to wire: it is the board's own **BOOT** button. Don't hold it while pressing EN/RST (that enters upload mode) |

GPIO33 appears on both boards. That's fine: they are separate boards.

---

## Why the dividers

The pH and turbidity sensors run on 5 V, so their output can reach 5 V, but an ESP32 pin
must stay **under 3.3 V**. The divider scales the output down: with 1k/2k or 10k/20k the pin
sees 2/3 of the sensor voltage. The code multiplies it back (`DIVIDER_RATIO = 1.5`).

**Never** connect a 5 V sensor output straight to a GPIO.

## Checklist before powering on

- [ ] All GNDs are connected together (sensor GND and ESP32 GND)
- [ ] The DS18B20 has its 4.7k pull-up
- [ ] pH and turbidity go **through** their dividers
- [ ] Every analog wire is on GPIO32–39 only
- [ ] Each sensor passes its bench test first: `pio run -e test_<sensor> -t upload -t monitor`

## Checklist: placeholder values to measure on the real hardware

These constants are guesses so the code runs. Measure each one, change it in the file
named, then tick it here.

- [x] **Servo portion angles**: `SERVO_REST_DEG` (hopper closed, 180) and `SERVO_DUMP_DEG`
      (hopper open, 60, set 7 Dec) in `src/gateway/control.cpp`. Find them with `test_servo`:
      type angles in the serial monitor until closed / open look right.
- [ ] **Servo times**: `SERVO_HOLD_MS` (held open, now 800) and `SERVO_RETURN_MS` (time to get
      back before the signal is cut, now 600) in `src/gateway/control.cpp`. Tune with the
      gateway console `feed` command until one portion drops reliably.
- [x] **Water danger line**: `REACHED_VOLTS` = 1.3 V (measured) in `include/water_level.h`.
- [ ] **Water clear level**: `CLEAR_VOLTS` (now 1.15) in `include/water_level.h`. With
      `test_water`, lower the water a little below the danger line and note the voltage.
      Must stay below 1.3 V, or the state flickers again.
- [ ] **Servo power**: on the full gateway (WiFi on), run `feed` about 10 times. If the board
      resets (`rst:0xf (BROWNOUT_RST)` in the monitor), give the servo its own 5 V supply.
