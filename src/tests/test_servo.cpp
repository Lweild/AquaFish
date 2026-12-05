// Bench test: hobby servo (SG90 or similar) for the feeder.
// Wiring: brown -> GND, red -> VIN (5 V), yellow -> GPIO18
// A big metal-gear servo (MG996R) needs its own 5 V supply; join its GND to the ESP32 GND.
// Expect: on start it sweeps 0 -> 90 -> 180 -> 90 degrees, then waits for commands.
// Commands (type in the serial monitor, press Enter):
//   0..180  move to that angle
//   sweep   run the start-up sweep again
//   off     stop the signal (servo goes limp, stops buzzing and drawing current)
#include <Arduino.h>
#include "pins.h"

// The servo reads one pulse every 20 ms (50 Hz); the pulse WIDTH sets the angle.
constexpr uint32_t SERVO_HZ  = 50;
constexpr uint8_t  RES_BITS  = 14;                     // 16384 steps per 20 ms period
constexpr uint32_t PERIOD_US = 1000000 / SERVO_HZ;     // 20000 us
// Pulse width at 0 and 180 degrees. Typical SG90 values; if the servo hits its end
// stop and buzzes at 0 or 180, move these toward 1500 a little.
constexpr uint32_t MIN_US = 500;
constexpr uint32_t MAX_US = 2400;

bool attached = false;

void writePulseUs(uint32_t us) {
  uint32_t duty = (uint64_t)us * ((1u << RES_BITS) - 1) / PERIOD_US;
  ledcWrite(PIN_SERVO, duty);
}

void moveTo(int angle) {
  angle = constrain(angle, 0, 180);
  if (!attached) {
    // LEDC is the ESP32's PWM hardware: it keeps sending pulses without the CPU.
    ledcAttach(PIN_SERVO, SERVO_HZ, RES_BITS);
    attached = true;
  }
  uint32_t us = map(angle, 0, 180, MIN_US, MAX_US);
  writePulseUs(us);
  Serial.printf("servo: %d deg (pulse %u us)\n", angle, (unsigned)us);
}

void stopSignal() {
  if (attached) {
    ledcDetach(PIN_SERVO);
    pinMode(PIN_SERVO, OUTPUT);
    digitalWrite(PIN_SERVO, LOW);
    attached = false;
  }
  Serial.println("servo: off (no signal)");
}

void sweep() {
  const int steps[] = {0, 90, 180, 90};
  for (int angle : steps) {
    moveTo(angle);
    delay(1000);  // give it time to get there
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println("\n[test_servo] start, sweeping");
  sweep();
  Serial.println("type an angle 0-180, 'sweep' or 'off'");
}

void loop() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.length() == 0) return;
  if (cmd == "sweep") {
    sweep();
  } else if (cmd == "off") {
    stopSignal();
  } else if (isDigit(cmd[0])) {
    moveTo(cmd.toInt());
  } else {
    Serial.printf("servo: unknown command \"%s\"\n", cmd.c_str());
  }
}
