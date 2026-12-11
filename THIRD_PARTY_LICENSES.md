# Third-party software

The sketches use the following components installed through the Arduino IDE Boards Manager or Library Manager. This repository distributes the project source and documentation. Dependencies keep their original license terms.

| Component | Used by | License and source |
| --- | --- | --- |
| Arduino AVR core 1.8.8 | Ride controller | Core Wiring code under [LGPL-2.1-or-later](https://github.com/arduino/ArduinoCore-avr/blob/1.8.8/cores/arduino/wiring.c). See the [Arduino AVR core](https://github.com/arduino/ArduinoCore-avr/tree/1.8.8) for component notices. |
| Arduino core for ESP32 4.0.0 | Display controller | Core primarily under [LGPL-2.1-or-later](https://github.com/espressif/arduino-esp32/blob/master/LICENSE.md). The board package includes Espressif SDK and toolchain components with their own notices. |
| U8g2 2.36.19 | Display controller | Library code under BSD-2-Clause, copyright © 2016 Oliver Kraus. See the [U8g2 license](https://github.com/olikraus/u8g2/blob/master/LICENSE). |
| X11 Helvetica Bold 18 (`u8g2_font_helvB18_tf`) | OLED title | The font is provided by U8g2. The Adobe Systems Incorporated and Digital Equipment Corporation copyright notices and permission terms appear under **X11 Fonts COUR, HELV, NCEN, TIM, SYMB** in the [U8g2 license](https://github.com/olikraus/u8g2/blob/master/LICENSE). |

If you distribute compiled firmware, review and include the applicable library, font, board-package and toolchain notices and meet the corresponding redistribution obligations. This repository contains no precompiled firmware.
