# Fly Around

Fly Around is a Mini-Fair model of a tower swing ride. An Arduino Uno runs the lift and gondolas. An independent ESP32-C6 animates four OLEDs around the top of the tower.

[Browse the mini-fair model catalog](https://mini-fair.com/en/models/).

| Sketch | Board | Purpose |
| --- | --- | --- |
| [Fly_Around.ino](Fly_Around/Fly_Around.ino) | Arduino Uno / Keyestudio UNO R3 328 Plus | Automatic ride cycle, two DC motors and two limit switches |
| [Fly_Around_Display.ino](Fly_Around_Display/Fly_Around_Display.ino) | ESP32-C6 | Scrolling title, tower-swing animation, chasing lights and fireworks |

## Hardware and wiring

### Arduino Uno and L298N

You need an Arduino Uno-compatible ATmega328P board, an L298N dual motor driver module, two N20 DC gearmotors and two normally open limit switches.

| Uno pin | Connector | Function |
| --- | --- | --- |
| D3 (PWM) | L298N ENA | Lift speed |
| D5 | L298N IN1 | Lift direction input 1 |
| D6 | L298N IN2 | Lift direction input 2 |
| D9 (PWM) | L298N ENB | Gondola speed |
| D10 | L298N IN3 | Gondola direction input 1 |
| D11 | L298N IN4 | Gondola direction input 2 |
| D2 | Bottom switch NO | Bottom limit, active LOW |
| D4 | Top switch NO | Top limit, active LOW |
| GND | L298N GND and both switch COM terminals | Common ground |

Connect the lift motor to OUT1/OUT2 and the gondola motor to OUT3/OUT4. Remove the ENA and ENB jumpers so the Uno can control speed. The limit switch inputs use the Uno's internal pull-ups.

Use a separate motor supply sized for the rated voltage and stall current of the fitted gearmotors. Connect its negative terminal to the driver and Uno ground. Follow the documentation for your exact L298N module when wiring its logic supply and setting its 5 V regulator jumper. Keep motor power disconnected during upload, since the lift homes automatically on reset. [ST L298 datasheet](https://www.st.com/resource/en/datasheet/l298.pdf)

### ESP32-C6 and four SSD1306 OLEDs

Mount the four 128 × 64 I²C OLEDs in numerical order around the tower. Each display has a separate software I²C bus at address `0x3C`, so all four can use the same address.

| Display | SDA | SCL |
| --- | --- | --- |
| OLED 1 | GPIO4 | GPIO5 |
| OLED 2 | GPIO6 | GPIO7 |
| OLED 3 | GPIO18 | GPIO19 |
| OLED 4 | GPIO2 | GPIO3 |

Power the ESP32-C6 board from a regulated 5 V USB supply. For modules rated for 3.3 V operation, connect each OLED's VCC to the ESP32-C6 board's 3V3 output and each OLED's GND to the board's GND. Keep the SDA and SCL pull-ups at 3.3 V. GPIO4 and GPIO5 are strapping pins, so check the board documentation if it stops booting with OLED 1 connected. [Espressif ESP32-C6 GPIO documentation](https://docs.espressif.com/projects/esp-idf/en/v5.4.1/esp32c6/api-reference/peripherals/gpio.html)

## Build and upload

1. Download or clone the repository. Keep each sketch in its matching subfolder.
2. For the motor controller, install **Arduino AVR Boards** in the Arduino IDE Boards Manager. Open `Fly_Around/Fly_Around.ino` and select **Arduino Uno**.
3. For the display controller, install **esp32 by Espressif Systems** in Boards Manager and **U8g2 by oliver** in Library Manager. Open `Fly_Around_Display/Fly_Around_Display.ino` and select your ESP32-C6 board. The generic build target is **ESP32C6 Dev Module**.
4. Select the corresponding serial port and upload each sketch to its own board.

Builds were verified with Arduino AVR Boards 1.8.8, Arduino ESP32 4.0.0 and U8g2 2.36.19.

```sh
arduino-cli compile --fqbn arduino:avr:uno Fly_Around
arduino-cli compile --fqbn esp32:esp32:esp32c6 Fly_Around_Display
```

## Automatic ride cycle

1. On power-up or reset, the lift homes downward, backs off the bottom switch and waits 10 seconds. The gondolas stay still during homing.
2. The gondolas ramp up to their starting speed. Once that speed is reached, the lift starts ascending. The gondolas switch to ride speed five seconds after upward travel starts if the lift is still ascending.
3. The lift measures the ascent time, backs off the top switch and holds for five seconds.
4. The lift descends to an estimated midway point based on the measured ascent time and holds for four seconds. The gondolas slow during the hold before the final descent.
5. The lift reaches the bottom switch, backs off and waits another 10 seconds before the next cycle.

Both sketches use 115200 baud for diagnostics. A confirmed ride-controller fault switches off both motor outputs and stays latched until restart. Check the fault reported in the serial monitor before resetting the Uno. The motor controller runs independently of the display controller.

## Configuration

Set these values near the top of the corresponding sketch.

| Setting | Default | Effect |
| --- | --- | --- |
| `RIDE_PAUSE_MS` | `10000` | Wait at the bottom before each ride |
| `BOTTOM_RELEASE_PWM` | `30` | Upward PWM while backing off the bottom switch |
| `START_ROTATION_PWM` / `ROTATION_PWM` / `LANDING_PWM` | `30` / `50` / `0` | Initial, ride and landing gondola speeds on the 0–255 PWM scale |
| `FULL_ROTATION_AFTER_LIFT_MS` | `5000` | Time from the start of upward travel to ride speed |
| `LIFT_UP_USES_IN1` | `true` | Motor polarity for upward travel |
| `BOTTOM_SWITCH_NC` / `TOP_SWITCH_NC` | `false` / `false` | Set a value to `true` for a normally closed switch |
| `UNEXPECTED_LIMIT_CONFIRM_MS` | `100` | Persistence required to fault on an unexpected limit signal. The lift stops as soon as the signal appears. |
| `RIDE_NAME` | `"Fly Around"` | Text rendered on the tower OLEDs |
| `TITLE_FRAME_US` | `21000` | Target interval between one-pixel title steps |
| `OLED_ADDRESS` | `0x3C` | Shared I²C address on the four independent OLED buses |

The title is drawn twice, on opposite sides of the tower. It scrolls two display widths before the next animation. Adjust `SHOW` in the display sketch to change the scene order and timing.

## License

The project sketches and documentation are available under the [MIT License](LICENSE). See [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for the Arduino cores, U8g2 and the display font.
