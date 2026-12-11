// SPDX-FileCopyrightText: 2026 RailCraft3D
// SPDX-License-Identifier: MIT

#include <Arduino.h>
#include <U8g2lib.h>
#include <driver/gpio.h>
#include <string.h>

namespace {

constexpr int16_t SCREEN_WIDTH = 128;
constexpr int16_t SCREEN_HEIGHT = 64;
constexpr uint8_t DISPLAY_COUNT = 4;
constexpr int16_t TITLE_SPACING = SCREEN_WIDTH * (DISPLAY_COUNT / 2);
constexpr uint16_t TITLE_TRAVEL_PIXELS = 2 * SCREEN_WIDTH;
constexpr uint8_t TILE_SIZE = 8;
constexpr uint8_t TILE_COLUMNS = SCREEN_WIDTH / TILE_SIZE;
constexpr uint8_t TILE_ROWS = SCREEN_HEIGHT / TILE_SIZE;

constexpr uint8_t OLED_ADDRESS = 0x3C;
constexpr char RIDE_NAME[] = "Fly Around";
constexpr int16_t TITLE_BASELINE = 39;
constexpr uint32_t TITLE_FRAME_US = 21000;  // One pixel per frame, targeting about 48 fps

enum class Scene : uint8_t { Title, Carousel, Lights, Fireworks };

struct Cue {
  Scene scene;
  uint16_t durationMs;
  uint32_t frameIntervalUs;
  const char* label;
};

constexpr Cue TITLE_CUE{Scene::Title, 0, TITLE_FRAME_US, "Fly Around"};
constexpr Cue SHOW[] = {
  TITLE_CUE, {Scene::Carousel, 5800, 50000, "Tower swing ride"},
  TITLE_CUE, {Scene::Lights, 4800, 35000, "Chasing lights"},
  TITLE_CUE, {Scene::Fireworks, 6200, 40000, "Fireworks"},
};
constexpr uint8_t SHOW_LENGTH = sizeof(SHOW) / sizeof(SHOW[0]);

// U8g2 constructor arguments: rotation, SCL, SDA, reset
U8G2_SSD1306_128X64_NONAME_F_SW_I2C oled1(
  U8G2_R0, /* SCL */ 5, /* SDA */ 4, U8X8_PIN_NONE);
U8G2_SSD1306_128X64_NONAME_F_SW_I2C oled2(
  U8G2_R0, /* SCL */ 7, /* SDA */ 6, U8X8_PIN_NONE);
U8G2_SSD1306_128X64_NONAME_F_SW_I2C oled3(
  U8G2_R0, /* SCL */ 19, /* SDA */ 18, U8X8_PIN_NONE);
U8G2_SSD1306_128X64_NONAME_F_SW_I2C oled4(
  U8G2_R0, /* SCL */ 3, /* SDA */ 2, U8X8_PIN_NONE);
U8G2* const displays[DISPLAY_COUNT] = { &oled1, &oled2, &oled3, &oled4 };

// U8g2 can share the drawing buffer across the four instances.
// Track the last frame sent to each OLED separately.
uint8_t lastSent[DISPLAY_COUNT][TILE_ROWS][SCREEN_WIDTH] = {};
int16_t titleWidth = 0;
uint16_t titleStep = 0;
uint8_t cueIndex = 0;
uint32_t sceneStartedAt = 0;
uint32_t lastFrameAt = 0;
uint32_t lastStatusAt = 0;
uint32_t framesSinceStatus = 0;
uint32_t longestFrameUs = 0;

uint8_t oledGpioAndDelay(u8x8_t* display, uint8_t command, uint8_t value, void* data) {
  switch (command) {
    case U8X8_MSG_GPIO_AND_DELAY_INIT: {
      // All four modules use SDA and SCL with no reset pin.
      // Open-drain outputs release the lines on HIGH without changing pin mode per bit.
      const auto scl = static_cast<gpio_num_t>(
        u8x8_GetPinValue(display, U8X8_MSG_GPIO_I2C_CLOCK));
      const auto sda = static_cast<gpio_num_t>(
        u8x8_GetPinValue(display, U8X8_MSG_GPIO_I2C_DATA));
      gpio_set_level(scl, 1);
      gpio_set_level(sda, 1);
      gpio_config_t config = {};
      config.pin_bit_mask = (1ULL << scl) | (1ULL << sda);
      config.mode = GPIO_MODE_INPUT_OUTPUT_OD;
      config.pull_up_en = GPIO_PULLUP_ENABLE;
      return gpio_config(&config) == ESP_OK;
    }

    case U8X8_MSG_GPIO_I2C_CLOCK:
    case U8X8_MSG_GPIO_I2C_DATA:
      return gpio_set_level(
        static_cast<gpio_num_t>(u8x8_GetPinValue(display, command)), value) == ESP_OK;

    default:
      // Let U8g2 handle I2C timing and the OLED protocol.
      return u8x8_gpio_and_delay_arduino(display, command, value, data);
  }
}

void drawStar(U8G2& display, int16_t x, int16_t y, uint8_t radius) {
  for (int16_t offset = -radius; offset <= radius; ++offset) {
    display.drawPixel(x + offset, y);
    display.drawPixel(x, y + offset);
  }
}

void drawTitle(U8G2& display, uint8_t displayIndex) {
  const int16_t startX = titleWidth < SCREEN_WIDTH ? (SCREEN_WIDTH - titleWidth) / 2 : 0;
  // Draw one title per half of the ring: OLEDs 1 and 3 match, as do OLEDs 2 and 4.
  const int16_t travelled = titleStep % TITLE_SPACING;
  const int16_t position = (startX + TITLE_SPACING - travelled) % TITLE_SPACING;
  const int16_t displayOffset = (displayIndex % (DISPLAY_COUNT / 2)) * SCREEN_WIDTH;
  const uint8_t starRadius = (titleStep / 7) % 2 + 1;

  for (int8_t wrap = -1; wrap <= 1; ++wrap) {
    const int16_t x = position + wrap * TITLE_SPACING - displayOffset;
    if (x < SCREEN_WIDTH && x + titleWidth > 0) {
      // U8g2 clips negative X coordinates at the left edge.
      display.drawStr(static_cast<u8g2_uint_t>(x), TITLE_BASELINE, RIDE_NAME);
    }
    const int16_t leadingStar = x - 9;
    const int16_t trailingStar = x + titleWidth + 8;
    if (leadingStar >= -2 && leadingStar < SCREEN_WIDTH + 2) {
      drawStar(display, leadingStar, 30, starRadius);
    }
    if (trailingStar >= -2 && trailingStar < SCREEN_WIDTH + 2) {
      drawStar(display, trailingStar, 30, 3 - starRadius);
    }
  }
}

int8_t wheelSin(uint8_t phase) {
  constexpr int8_t SINE[] = {
     0,  6, 12, 18, 23, 27, 30, 31, 32, 31, 30, 27, 23, 18, 12,  6,
     0, -6,-12,-18,-23,-27,-30,-31,-32,-31,-30,-27,-23,-18,-12, -6,
  };
  return SINE[phase % 32];
}

uint8_t easedDistance(uint16_t elapsed, uint16_t duration, uint8_t distance) {
  const uint32_t t = elapsed * 256UL / duration;
  return (distance * (t * t * (768 - 2 * t)) + (1UL << 23)) >> 24;
}

void drawSeats(U8G2& display, int16_t y, uint8_t phase, bool foreground) {
  for (uint8_t seat = 0; seat < 6; ++seat) {
    const uint8_t angle = phase + seat * 32 / 6;
    const int16_t depth = wheelSin(angle);
    if ((depth >= 0) != foreground) {
      continue;
    }
    const int16_t side = wheelSin(angle + 8);
    const int16_t hangerX = 64 + side * 16 / 32;
    const int16_t seatX = 64 + side * 27 / 32;
    const int16_t seatY = y + 13 + depth / 6;
    display.drawLine(hangerX, y + 1, seatX, seatY);
    display.drawHLine(seatX - 2, seatY + 1, 5);
    display.drawPixel(seatX + 2, seatY);
  }
}

void drawCarousel(U8G2& display, uint8_t displayIndex, uint16_t sceneMs) {
  constexpr int16_t LOW_Y = 39;
  constexpr int16_t HIGH_Y = 17;
  int16_t y = HIGH_Y;
  if (sceneMs < 2900) {
    y = LOW_Y - easedDistance(sceneMs, 2900, LOW_Y - HIGH_Y);
  } else if (sceneMs >= 4200) {
    y = HIGH_Y + easedDistance(sceneMs - 4200, 1600, LOW_Y - HIGH_Y);
  }

  display.drawFrame(61, 7, 7, 51);
  for (int16_t rungY = 10; rungY <= 50; rungY += 8) {
    display.drawLine(62, rungY, 66, rungY + 5);
  }
  display.drawHLine(48, 58, 33);
  display.drawHLine(52, 60, 25);
  display.drawPixel(64, 4);

  const uint8_t phase = (sceneMs / 65 + displayIndex * 3) % 32;
  drawSeats(display, y, phase, false);
  display.drawTriangle(43, y, 64, y - 7, 85, y);
  display.drawHLine(46, y + 2, 37);
  drawSeats(display, y, phase, true);
}

void drawLightChase(U8G2& display, uint8_t displayIndex, uint16_t sceneMs) {
  constexpr uint8_t LAMP_SPACING = 8;
  constexpr uint8_t LAMPS_PER_OLED = SCREEN_WIDTH / LAMP_SPACING;
  constexpr uint8_t LAMP_COUNT = LAMPS_PER_OLED * DISPLAY_COUNT;
  const uint8_t step = (sceneMs / 70) % LAMP_COUNT;

  for (uint8_t lane = 0; lane < 2; ++lane) {
    const uint8_t y = lane == 0 ? 23 : 41;
    for (uint8_t lamp = 0; lamp < LAMPS_PER_OLED; ++lamp) {
      const uint8_t x = lamp * LAMP_SPACING + LAMP_SPACING / 2;
      const uint8_t ringLamp = displayIndex * LAMPS_PER_OLED + lamp;
      // Two rows of lights chase in opposite directions, each with two bright spots.
      const uint8_t tail = lane == 0
        ? (LAMP_COUNT + step - ringLamp) % (LAMP_COUNT / 2)
        : (LAMP_COUNT + ringLamp + step + 8) % (LAMP_COUNT / 2);
      if (tail < 4) {
        display.drawDisc(x, y, tail == 0 ? 3 : (tail == 1 ? 2 : 1));
      } else {
        display.drawPixel(x, y);
      }
    }
  }
}

void drawFireworks(U8G2& display, uint8_t displayIndex, uint16_t sceneMs) {
  struct Launch {
    uint16_t startMs;
    uint8_t displayIndex;
    int16_t x;
    int16_t y;
  };
  constexpr Launch LAUNCHES[] = {
    {80, 0, 37, 24}, {820, 1, 88, 21}, {1570, 2, 42, 23},
    {2290, 3, 83, 22}, {3570, 0, 91, 23}, {4310, 1, 38, 21},
    {4430, 2, 83, 25}, {4590, 3, 37, 20},
  };
  constexpr uint16_t ASCENT_MS = 580;
  constexpr uint16_t BURST_MS = 980;

  for (const Launch& launch : LAUNCHES) {
    if (launch.displayIndex != displayIndex || sceneMs < launch.startMs) {
      continue;
    }
    const uint16_t age = sceneMs - launch.startMs;
    if (age < ASCENT_MS) {
      const int16_t y = 60 - (60 - launch.y) * static_cast<int32_t>(age) / ASCENT_MS;
      display.drawPixel(launch.x, y);
      display.drawVLine(launch.x, y + 2, 3);
      display.drawPixel(launch.x + 1, y + 5);
    } else if (age < ASCENT_MS + BURST_MS) {
      const uint16_t burstAge = age - ASCENT_MS;
      const int16_t gravity = burstAge * static_cast<uint32_t>(burstAge) / 110000;
      const int16_t radius = 2 + (28 - easedDistance(BURST_MS - burstAge, BURST_MS, 28));
      if (burstAge < 130) {
        drawStar(display, launch.x, launch.y, 3);
      }
      for (uint8_t ray = 0; ray < 12; ++ray) {
        if (burstAge >= 620 && (burstAge / 70 + ray) % 3 == 0) {
          continue;
        }
        const uint8_t angle = ray * 32 / 12;
        const int16_t distance = radius - ray % 3;
        const int16_t x = launch.x + wheelSin(angle + 8) * distance / 32;
        const int16_t y = launch.y + wheelSin(angle) * distance / 32 + gravity;
        display.drawPixel(x, y);
        if (burstAge < 600) {
          display.drawPixel(x + 1, y);
        }
      }
    }
  }
}

bool tileChanged(const uint8_t* current, const uint8_t* previous, uint8_t tile) {
  const uint16_t offset = tile * TILE_SIZE;
  return memcmp(current + offset, previous + offset, TILE_SIZE) != 0;
}

void sendChangedTiles(U8G2& display, uint8_t displayIndex) {
  const uint8_t* buffer = display.getBufferPtr();
  for (uint8_t row = 0; row < TILE_ROWS; ++row) {
    const uint8_t* current = buffer + row * SCREEN_WIDTH;
    uint8_t* previous = lastSent[displayIndex][row];
    if (memcmp(current, previous, SCREEN_WIDTH) == 0) {
      continue;
    }

    // Send nearby changes in one transfer. Skip larger gaps to keep
    // scattered sparks from forcing updates across half the display.
    uint8_t tile = 0;
    while (tile < TILE_COLUMNS) {
      if (!tileChanged(current, previous, tile)) {
        ++tile;
        continue;
      }

      const uint8_t first = tile++;
      uint8_t end = tile;
      while (tile < TILE_COLUMNS && tile - end <= 1) {
        if (tileChanged(current, previous, tile++)) {
          end = tile;
        }
      }
      display.updateDisplayArea(first, row, end - first, 1);
      memcpy(previous + first * TILE_SIZE, current + first * TILE_SIZE,
             (end - first) * TILE_SIZE);
    }
  }
}

void renderFrame(Scene scene, uint16_t sceneMs) {
  for (uint8_t i = 0; i < DISPLAY_COUNT; ++i) {
    U8G2& display = *displays[i];
    display.clearBuffer();
    switch (scene) {
      case Scene::Title:     drawTitle(display, i); break;
      case Scene::Carousel:  drawCarousel(display, i, sceneMs); break;
      case Scene::Lights:    drawLightChase(display, i, sceneMs); break;
      case Scene::Fireworks: drawFireworks(display, i, sceneMs); break;
    }
    sendChangedTiles(display, i);
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  for (U8G2* display : displays) {
    display->setI2CAddress(OLED_ADDRESS << 1);
    display->getU8x8()->gpio_and_delay_cb = oledGpioAndDelay;
    display->begin();  // Initialize the OLED with empty display RAM.
    display->setFont(u8g2_font_helvB18_tf);
  }
  titleWidth = oled1.getStrWidth(RIDE_NAME);
  renderFrame(SHOW[0].scene, 0);
  lastFrameAt = micros();
  sceneStartedAt = lastFrameAt;
  lastStatusAt = lastFrameAt;
}

void loop() {
  const uint32_t now = micros();
  const Cue& cue = SHOW[cueIndex];
  if (now - lastFrameAt < cue.frameIntervalUs) {
    delay(1);
    return;
  }

  lastFrameAt = now;
  uint32_t sceneMs = (now - sceneStartedAt) / 1000;
  // Switch to the next effect after the title travels two display widths.
  if (cue.scene == Scene::Title ? titleStep >= TITLE_TRAVEL_PIXELS
                               : sceneMs >= cue.durationMs) {
    cueIndex = (cueIndex + 1) % SHOW_LENGTH;
    sceneStartedAt = now;
    titleStep = 0;
    sceneMs = 0;
  } else if (cue.scene == Scene::Title) {
    // Advance the title by one pixel even when a transfer takes longer.
    ++titleStep;
  }
  renderFrame(SHOW[cueIndex].scene, sceneMs);
  const uint32_t frameUs = micros() - now;
  if (frameUs > longestFrameUs) {
    longestFrameUs = frameUs;
  }
  ++framesSinceStatus;

  const uint32_t elapsedUs = now - lastStatusAt;
  if (elapsedUs >= 1000000) {
    Serial.printf("%s | %.1f fps | max frame time %.1f ms\n",
                  SHOW[cueIndex].label, framesSinceStatus * 1000000.0 / elapsedUs,
                  longestFrameUs / 1000.0);
    framesSinceStatus = 0;
    longestFrameUs = 0;
    lastStatusAt = now;
  }
}
