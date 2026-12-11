// SPDX-FileCopyrightText: 2026 RailCraft3D
// SPDX-License-Identifier: MIT

#include <Arduino.h>

// Fly Around with the L298N: motor A raises and lowers the lift, and motor B spins the gondolas.
// PWM is on ENA (D3) and ENB (D9). Remove both enable jumpers.
// On power-up, the lift homes at the bottom before starting automatic operation.
// The serial monitor reports status at 115200 baud.
// Limit switches: COM to GND, bottom NO to D2, and top NO to D4.

namespace {

struct Motor {
  const uint8_t enable;
  const uint8_t in1;
  const uint8_t in2;
  int16_t duty;
};

// L298N: Enable (PWM), first direction input, second direction input.
Motor liftMotor{3, 5, 6, 0};       // ENA, IN1, IN2; motor A on OUT1/OUT2
Motor rotationMotor{9, 10, 11, 0}; // ENB, IN3, IN4; motor B on OUT3/OUT4
constexpr uint8_t BOTTOM_PIN = 2;
constexpr uint8_t TOP_PIN = 4;

// true = normally closed (NC): grounded when released, open when pressed.
// false = normally open (NO): open when released, grounded when pressed.
constexpr bool BOTTOM_SWITCH_NC = false;
constexpr bool TOP_SWITCH_NC = false;
constexpr bool LIFT_UP_USES_IN1 = true;

constexpr uint8_t UP_PWM = 170;
constexpr uint8_t DOWN_PWM = 145;
constexpr uint8_t BOTTOM_RELEASE_PWM = 30;  // Gentle backoff from the bottom switch
constexpr uint8_t START_ROTATION_PWM = 30;  // Slow gondola speed before acceleration
constexpr uint8_t ROTATION_PWM = 50;
constexpr uint8_t LANDING_PWM = 0;
constexpr uint32_t SPIN_UP_RAMP_MS = 2000;  // Ramp from 0 to START_ROTATION_PWM
constexpr uint32_t FULL_ROTATION_AFTER_LIFT_MS = 5000;  // From the start of upward travel
static_assert(START_ROTATION_PWM <= ROTATION_PWM,
              "START_ROTATION_PWM must not exceed ROTATION_PWM.");
constexpr uint32_t TOP_HOLD_MS = 5000;
constexpr uint8_t DESCENT_TO_MIDPOINT_PERCENT = 50;
constexpr uint32_t MIDWAY_HOLD_MS = 4000;
constexpr uint32_t LANDING_RAMP_MS = 2000;
constexpr uint32_t REVERSE_PAUSE_MS = 150;
constexpr uint32_t RELEASE_TIMEOUT_MS = 1500;
constexpr uint32_t SPIN_DOWN_MS = 2200;
constexpr uint32_t MAX_LIFT_TRAVEL_MS = 15000;
constexpr uint32_t LEAVE_SWITCH_MS = 2000;
constexpr uint32_t DEBOUNCE_MS = 25;
constexpr uint32_t CONFIRM_LIMIT_MS = 200;
constexpr uint32_t UNEXPECTED_LIMIT_CONFIRM_MS = 100;
constexpr uint32_t POWER_ON_WAIT_MS = 500;
constexpr uint32_t RIDE_PAUSE_MS = 10000;  // Waiting time at the bottom before each ride

struct LimitSwitch {
  uint8_t pin;
  bool normallyClosed;
  bool rawActive;
  bool active;
  uint32_t changedAt;

  bool readActive() const {
    return digitalRead(pin) == (normallyClosed ? HIGH : LOW);
  }

  void begin(uint32_t now) {
    pinMode(pin, INPUT_PULLUP);
    rawActive = active = readActive();
    changedAt = now;
  }

  void update(uint32_t now) {
    const bool reading = readActive();
    if (reading != rawActive) {
      rawActive = reading;
      changedAt = now;
    }
    if (settled(now)) {
      active = rawActive;
    }
  }

  bool settled(uint32_t now) const {
    return now - changedAt >= DEBOUNCE_MS;
  }

  bool activeFor(uint32_t now, uint32_t duration) const {
    return rawActive && now - changedAt >= duration;
  }
};

LimitSwitch bottom{BOTTOM_PIN, BOTTOM_SWITCH_NC, false, false, 0};
LimitSwitch top{TOP_PIN, TOP_SWITCH_NC, false, false, 0};

enum class Phase : uint8_t {
  PowerOn, BetweenRides, SpinUp, Raise, ReleaseLimit, AtTop,
  LowerFirst, MidwayHold, LowerFinal, SpinDown, Home, Fault
};

Phase phase = Phase::PowerOn;
uint8_t rotationPwm = 0;
uint32_t phaseAt = 0;
bool limitSeen = false;
uint32_t limitSeenAt = 0;
bool originWasClear = false;
bool parkedAtBottom = false;
bool releasingTop = false;
Phase afterRelease = Phase::BetweenRides;
bool liftStarted = false;
uint32_t liftStartedAt = 0;
uint32_t ascentTimeMs = 0;
uint32_t firstDescentMs = 0;
uint8_t landingRampStartPwm = 0;
uint8_t spinDownStartPwm = 0;

void initMotor(Motor& motor) {
  // Disable the bridge before configuring the direction outputs.
  digitalWrite(motor.enable, LOW);
  pinMode(motor.enable, OUTPUT);
  digitalWrite(motor.in1, LOW);
  digitalWrite(motor.in2, LOW);
  pinMode(motor.in1, OUTPUT);
  pinMode(motor.in2, OUTPUT);
  motor.duty = 0;
}

void driveMotor(Motor& motor, int16_t duty) {
  if (duty == 0) {
    digitalWrite(motor.enable, LOW);
    digitalWrite(motor.in1, LOW);
    digitalWrite(motor.in2, LOW);
  } else if (duty != motor.duty) {
    const bool forward = duty > 0;
    if (motor.duty == 0 || forward != (motor.duty > 0)) {
      // Disable the bridge before changing direction.
      digitalWrite(motor.enable, LOW);
      digitalWrite(motor.in1, forward ? HIGH : LOW);
      digitalWrite(motor.in2, forward ? LOW : HIGH);
    }
    analogWrite(motor.enable, forward ? duty : -duty);
  }
  motor.duty = duty;
}

void stopMotors() {
  rotationPwm = 0;
  driveMotor(liftMotor, 0);
  driveMotor(rotationMotor, 0);
}

void driveLift(bool up, int16_t pwm) {
  driveMotor(liftMotor, up == LIFT_UP_USES_IN1 ? pwm : -pwm);
}

void enter(Phase next, uint32_t now) {
  phase = next;
  phaseAt = now;
  limitSeen = false;
  originWasClear = false;
  liftStarted = false;
  if (next == Phase::Raise || next == Phase::LowerFirst ||
      next == Phase::LowerFinal || next == Phase::Home ||
      next == Phase::ReleaseLimit || next == Phase::Fault) {
    parkedAtBottom = false;
  }
}

void fault(const __FlashStringHelper* reason, uint32_t now) {
  stopMotors();
  enter(Phase::Fault, now);
  Serial.print(F("Fault: "));
  Serial.println(reason);
  Serial.println(F("Motors off. Correct the fault before restarting the controller."));
}

bool waitForClearLimit(const LimitSwitch& limit, const __FlashStringHelper* reason,
                       uint32_t now) {
  if (!limit.rawActive && limit.settled(now)) {
    return false;
  }
  // An unexpected raw signal stops the lift immediately. A sustained
  // signal triggers a fault.
  driveMotor(liftMotor, 0);
  if (limit.activeFor(now, UNEXPECTED_LIMIT_CONFIRM_MS)) {
    fault(reason, now);
  }
  return true;
}

void beginRelease(bool atTop, Phase next, uint32_t now) {
  driveMotor(liftMotor, 0);
  releasingTop = atTop;
  afterRelease = next;
  enter(Phase::ReleaseLimit, now);
  Serial.println(atTop ? F("Top reached. Backing off the limit switch.")
                       : F("Bottom reached. Backing off the limit switch."));
}

void beginHoming(uint32_t now) {
  stopMotors();
  if (bottom.rawActive) {
    beginRelease(false, Phase::BetweenRides, now);
  } else {
    enter(Phase::Home, now);
    Serial.println(F("Homing downward."));
  }
}

void serviceRelease(uint32_t now) {
  const LimitSwitch& limit = releasingTop ? top : bottom;
  const LimitSwitch& opposite = releasingTop ? bottom : top;
  const uint32_t elapsed = now - phaseAt;
  if (elapsed >= REVERSE_PAUSE_MS + RELEASE_TIMEOUT_MS) {
    fault(F("The limit switch did not release during backoff."), now);
    return;
  }
  if (waitForClearLimit(opposite, F("Opposite limit switch active during backoff."), now)) {
    return;
  }

  if (!limit.rawActive) {
    // Stop the lift at the first release signal, then debounce the contact.
    driveMotor(liftMotor, 0);
    if (!limit.active && limit.settled(now)) {
      parkedAtBottom = !releasingTop;
      if (afterRelease == Phase::SpinDown) {
        spinDownStartPwm = rotationPwm;
      }
      enter(afterRelease, now);
      Serial.println(releasingTop ? F("Top limit switch released.")
                                  : F("Bottom limit switch released."));
      if (phase == Phase::BetweenRides) {
        Serial.println(F("Parked at the bottom. The ride starts after the pause."));
      } else if (phase == Phase::SpinUp) {
        Serial.println(F("Gondolas are ramping up to starting speed."));
      }
    }
  } else if (elapsed >= REVERSE_PAUSE_MS) {
    if (releasingTop) {
      driveLift(false, DOWN_PWM);
    } else {
      driveLift(true, BOTTOM_RELEASE_PWM);
    }
  }
}

void serviceLift(bool up, uint32_t now) {
  const LimitSwitch& target = up ? top : bottom;
  const LimitSwitch& origin = up ? bottom : top;
  if (target.rawActive && !limitSeen) {
    // Stop the lift at the first signal. Keep the motor off while
    // confirming the contact before advancing to the next phase.
    driveMotor(liftMotor, 0);
    limitSeen = true;
    limitSeenAt = now;
    if (up && liftStarted) {
      ascentTimeMs = now - liftStartedAt;
    }
  }

  if (limitSeen) {
    if (target.rawActive && target.active && target.settled(now)) {
      if (up) {
        if (ascentTimeMs == 0) {
          fault(F("Top limit switch active before upward travel started."), now);
          return;
        }
        Serial.print(F("Ascent time: "));
        Serial.print(ascentTimeMs);
        Serial.println(F(" ms"));
        beginRelease(true, Phase::AtTop, now);
      } else {
        if (phase == Phase::LowerFirst) {
          Serial.println(F("Bottom reached before the estimated midway stop."));
        }
        beginRelease(false, phase == Phase::Home ? Phase::BetweenRides : Phase::SpinDown, now);
      }
    } else if (now - limitSeenAt >= CONFIRM_LIMIT_MS) {
      fault(F("Limit switch signal did not settle."), now);
    }
    return;
  }

  const uint32_t elapsed = now - phaseAt;
  const uint32_t earlierTravel = phase == Phase::LowerFinal ? firstDescentMs : 0;
  if (earlierTravel + elapsed >= MAX_LIFT_TRAVEL_MS) {
    fault(F("Lift timed out before reaching the limit switch."), now);
    return;
  }
  if (!origin.rawActive && !origin.active && origin.settled(now)) {
    originWasClear = true;
  }
  if (originWasClear &&
      waitForClearLimit(origin, F("Opposite limit switch active. Check lift direction."), now)) {
    return;
  }
  if (!originWasClear && elapsed >= LEAVE_SWITCH_MS &&
      origin.activeFor(now, UNEXPECTED_LIMIT_CONFIRM_MS)) {
    fault(F("Starting limit switch did not release. Check lift direction."), now);
    return;
  }

  const uint32_t halfwayMs = ascentTimeMs * DESCENT_TO_MIDPOINT_PERCENT / 100;
  if (phase == Phase::LowerFirst && liftStarted && now - liftStartedAt >= halfwayMs) {
    firstDescentMs = now - liftStartedAt;
    driveMotor(liftMotor, 0);
    landingRampStartPwm = rotationPwm;
    enter(Phase::MidwayHold, now);
    Serial.println(F("Midway stop reached. Descent resumes after the hold."));
    return;
  }

  if (!liftStarted) {
    liftStarted = true;
    liftStartedAt = now;
  }
  driveLift(up, up ? UP_PWM : DOWN_PWM);
  if (up && rotationPwm < ROTATION_PWM &&
      now - liftStartedAt >= FULL_ROTATION_AFTER_LIFT_MS) {
    rotationPwm = ROTATION_PWM;
    Serial.println(F("Gondolas are at ride speed."));
  }
}

bool faultIfSwitchActiveDuringHold(uint32_t now) {
  // The lift is stationary. Let brief pulses on the input lines pass.
  const bool bottomConfirmed = bottom.activeFor(now, UNEXPECTED_LIMIT_CONFIRM_MS);
  const bool topConfirmed = top.activeFor(now, UNEXPECTED_LIMIT_CONFIRM_MS);
  if (bottomConfirmed && topConfirmed) {
    fault(F("Both limit switches (bottom D2 and top D4) are active during the hold."), now);
  } else if (bottomConfirmed) {
    fault(F("Bottom limit switch D2 is active during the hold."), now);
  } else if (topConfirmed) {
    fault(F("Top limit switch D4 is active during the hold."), now);
  } else {
    return false;
  }
  return true;
}

bool readyToLeaveHold(uint32_t now, uint32_t holdMs) {
  const uint32_t elapsed = now - phaseAt;
  if (elapsed < holdMs) {
    return false;
  }
  if (!bottom.rawActive && !top.rawActive && bottom.settled(now) && top.settled(now)) {
    return true;
  }
  if (elapsed - holdMs >= CONFIRM_LIMIT_MS) {
    fault(F("Limit switch signal did not settle before descent."), now);
  }
  return false;
}

void serviceRide(uint32_t now) {
  const uint32_t elapsed = now - phaseAt;
  switch (phase) {
    case Phase::PowerOn:
      if (elapsed >= POWER_ON_WAIT_MS && bottom.settled(now) && top.settled(now)) {
        beginHoming(now);
      }
      break;

    case Phase::BetweenRides:
      if (!parkedAtBottom) {
        fault(F("Bottom position unknown before automatic start."), now);
      } else if (waitForClearLimit(top, F("Top limit switch active during the pause between rides."), now)) {
        break;
      } else if (elapsed >= RIDE_PAUSE_MS && bottom.settled(now)) {
        if (!bottom.rawActive) {
          enter(Phase::SpinUp, now);
          Serial.println(F("Gondolas are ramping up to starting speed."));
        } else if (bottom.activeFor(now, UNEXPECTED_LIMIT_CONFIRM_MS)) {
          beginRelease(false, Phase::SpinUp, now);
        }
      }
      break;

    case Phase::Fault:
      break;

    case Phase::SpinUp:
      if (!parkedAtBottom) {
        fault(F("Lift left the bottom position before ascent."), now);
      } else if (waitForClearLimit(bottom, F("Bottom limit switch active during spin-up."), now) ||
                 waitForClearLimit(top, F("Top limit switch active during spin-up."), now)) {
        break;
      } else if (elapsed < SPIN_UP_RAMP_MS) {
        rotationPwm = elapsed * START_ROTATION_PWM / SPIN_UP_RAMP_MS;
      } else {
        rotationPwm = START_ROTATION_PWM;
        ascentTimeMs = 0;
        enter(Phase::Raise, now);
        Serial.println(F("Starting speed reached. The lift is ascending."));
      }
      break;

    case Phase::Raise:
      serviceLift(true, now);
      break;

    case Phase::ReleaseLimit:
      serviceRelease(now);
      break;

    case Phase::AtTop:
      if (!faultIfSwitchActiveDuringHold(now) && readyToLeaveHold(now, TOP_HOLD_MS)) {
        firstDescentMs = 0;
        enter(Phase::LowerFirst, now);
        Serial.println(F("The lift is descending to the midway stop."));
      }
      break;

    case Phase::LowerFirst:
    case Phase::LowerFinal:
    case Phase::Home:
      serviceLift(false, now);
      break;

    case Phase::MidwayHold: {
      if (faultIfSwitchActiveDuringHold(now)) {
        break;
      }
      // On a short ascent, the gondolas may still be at starting speed.
      const uint8_t landingTarget = LANDING_PWM < landingRampStartPwm
        ? LANDING_PWM : landingRampStartPwm;
      if (elapsed >= MIDWAY_HOLD_MS) {
        rotationPwm = landingTarget;
        if (readyToLeaveHold(now, MIDWAY_HOLD_MS)) {
          enter(Phase::LowerFinal, now);
          Serial.println(F("The lift continues down at reduced gondola speed."));
        }
      } else if (elapsed >= MIDWAY_HOLD_MS - LANDING_RAMP_MS) {
        const uint32_t rampElapsed = elapsed - (MIDWAY_HOLD_MS - LANDING_RAMP_MS);
        const uint8_t reduction =
          rampElapsed * (landingRampStartPwm - landingTarget) / LANDING_RAMP_MS;
        rotationPwm = landingRampStartPwm - reduction;
      }
      break;
    }

    case Phase::SpinDown:
      if (!parkedAtBottom) {
        fault(F("Lift left the bottom position during spin-down."), now);
      } else if (waitForClearLimit(bottom, F("Bottom limit switch active during spin-down."), now) ||
                 waitForClearLimit(top, F("Top limit switch active during spin-down."), now)) {
        break;
      } else if (elapsed >= SPIN_DOWN_MS) {
        stopMotors();
        enter(Phase::BetweenRides, now);
        Serial.println(F("Ride complete. The next ride starts after the pause."));
      } else {
        rotationPwm = (SPIN_DOWN_MS - elapsed) * spinDownStartPwm / SPIN_DOWN_MS;
      }
      break;
  }
}

}  // namespace

void setup() {
  initMotor(liftMotor);
  initMotor(rotationMotor);
  stopMotors();
  Serial.begin(115200);
  const uint32_t now = millis();
  bottom.begin(now);
  top.begin(now);
  enter(Phase::PowerOn, now);
  Serial.println(F("Fly Around L298N | Automatic operation"));
  Serial.println(F("Homing automatically on power-up."));
}

void loop() {
  const uint32_t now = millis();
  bottom.update(now);
  top.update(now);
  if (phase != Phase::Fault) {
    if (bottom.rawActive && top.rawActive) {
      driveMotor(liftMotor, 0);
      if (bottom.activeFor(now, UNEXPECTED_LIMIT_CONFIRM_MS) &&
          top.activeFor(now, UNEXPECTED_LIMIT_CONFIRM_MS)) {
        fault(F("Both limit switches are active. Check wiring and the NC/NO settings."), now);
      }
    } else {
      serviceRide(now);
    }
  }

  driveMotor(rotationMotor, rotationPwm);
}
