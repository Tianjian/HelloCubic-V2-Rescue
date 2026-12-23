/*
 * Minimal ST7789 240x240 status display for HelloCubic V2.
 *
 * Pins and the vendor ST7789 initialization sequence come from the stock
 * firmware reverse-engineering notes (analysis/HelloCubic-V2-外设引脚-逆向结果.md):
 *   SCLK=21, MISO=13, MOSI=22, DC=19, RST=23, CS unused, BL=25.
 *
 * The reflector assembly requires one more 180-degree rotation relative to
 * the v1.5.1 output.  This build applies a software horizontal flip (which is
 * equivalent to rotating the current image by 180 degrees); MADCTL stays RGB
 * (0x00).  Do not add another transform on top.
 * All drawing is kept after WiFi/Web startup so a display problem cannot
 * prevent the rescue AP/HTTP service from being brought up.
 */

#include <Arduino.h>
#include <SPI.h>
#include <esp_system.h>
#include "config.h"
#include "display.h"
#include "font5x7.h"

#if ENABLE_DISPLAY

static const uint16_t RGB565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
static const uint16_t COL_BLACK  = RGB565(0, 0, 0);
static const uint16_t COL_WHITE  = RGB565(255, 255, 255);
static const uint16_t COL_GREY   = RGB565(150, 150, 150);
static const uint16_t COL_CYAN   = RGB565(0, 220, 255);
static const uint16_t COL_GREEN  = RGB565(0, 220, 80);
static const uint16_t COL_YELLOW = RGB565(255, 210, 0);
static const uint16_t COL_RED    = RGB565(255, 50, 50);

static bool s_ready = false;
static bool s_apOk = false;
static bool s_flashOk = false;
static uint32_t s_flashSize = 0;
static uint8_t s_rotation = DISPLAY_ROTATION;
static uint8_t s_brightness = DISPLAY_BRIGHTNESS;
static uint8_t s_madctl = 0;
static char s_running[16] = "?";
static char s_other[16] = "?";

// ---------------------------------------------------------------------------
// Low level ST7789
// ---------------------------------------------------------------------------

static void tftCmd(uint8_t cmd) {
  digitalWrite(TFT_DC_PIN, LOW);
  SPI.transfer(cmd);
}

static void tftData(uint8_t data) {
  digitalWrite(TFT_DC_PIN, HIGH);
  SPI.transfer(data);
}

static void tftData16(uint16_t data) {
  digitalWrite(TFT_DC_PIN, HIGH);
  SPI.transfer((uint8_t)(data >> 8));
  SPI.transfer((uint8_t)(data & 0xFF));
}

static void tftSetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
  tftCmd(0x2A);
  tftData16(x0);
  tftData16(x1);
  tftCmd(0x2B);
  tftData16(y0);
  tftData16(y1);
  tftCmd(0x2C);
}

static void tftMadtl(uint8_t madctl) {
  tftCmd(0x36);
  tftData(madctl);
}

static uint8_t madctlForRotation(uint8_t r) {
  (void)r;
  // The panel's MADCTL MX/MY bits did not affect this unit (only MV and BGR
  // appeared to).  With the reflector installed the correct direct-view LCD
  // orientation is upside down, so no software rotation is applied; MADCTL is
  // left at plain RGB.
  return 0x00;
}

static void tftFillScreen(uint16_t color) {
  tftSetWindow(0, 0, 239, 239);
  for (uint32_t i = 0; i < 240UL * 240UL; i++) {
    tftData16(color);
  }
}

static const bool SW_FLIP_HORIZONTAL = true; // v1.5.2: rotate 180 degrees from the v1.5.1 output

static void tftFillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color) {
  if (x >= 240 || y >= 240 || w == 0 || h == 0) return;
  if (x + w > 240) w = 240 - x;
  if (y + h > 240) h = 240 - y;
  if (SW_FLIP_HORIZONTAL) {
    x = 240 - (x + w);
  }
  tftSetWindow(x, y, x + w - 1, y + h - 1);
  uint32_t n = (uint32_t)w * h;
  for (uint32_t i = 0; i < n; i++) tftData16(color);
}

static void tftDrawChar(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t scale) {
  if (c < 0x20 || c > 0x7E) c = '?';
  const uint16_t w = 5 * scale;
  const uint16_t h = 7 * scale;
  if (x + w > 240 || y + h > 240) return;
  if (SW_FLIP_HORIZONTAL) {
    x = 240 - (x + w);
  }
  tftSetWindow(x, y, x + w - 1, y + h - 1);
  const uint8_t *g = &FONT5X7_ASCII[(uint8_t)(c - 0x20) * 5];
  if (SW_FLIP_HORIZONTAL) {
    for (int row = 0; row < 7; row++) {
      for (int sy = 0; sy < (int)scale; sy++) {
        for (int col = 4; col >= 0; col--) {
          uint8_t bits = pgm_read_byte(g + col);
          uint16_t color = (bits & (1 << row)) ? fg : bg;
          for (int sx = (int)scale - 1; sx >= 0; sx--) tftData16(color);
        }
      }
    }
  } else {
    for (uint8_t row = 0; row < 7; row++) {
      for (uint8_t sy = 0; sy < scale; sy++) {
        for (uint8_t col = 0; col < 5; col++) {
          uint8_t bits = pgm_read_byte(g + col);
          uint16_t color = (bits & (1 << row)) ? fg : bg;
          for (uint8_t sx = 0; sx < scale; sx++) tftData16(color);
        }
      }
    }
  }
}

static uint16_t tftDrawText(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg, uint8_t scale) {
  while (*text && x + 5 * scale <= 240) {
    tftDrawChar(x, y, *text++, fg, bg, scale);
    x += 6 * scale;
  }
  return x;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

static void drawStaticScreen() {
  s_ready = true; // allow setRotation to redraw while we build
  tftFillScreen(COL_BLACK);

  tftDrawText(6, 4, "HelloCubic V2", COL_CYAN, COL_BLACK, 2);
  tftDrawText(6, 26, "RESCUE " FW_VERSION, COL_GREEN, COL_BLACK, 1);
  tftFillRect(6, 38, 228, 1, COL_GREY);

  tftDrawText(6, 48, s_apOk ? "AP  READY" : "AP  FAILED",
              s_apOk ? COL_GREEN : COL_RED, COL_BLACK, 1);
  tftDrawText(6, 64, "SSID HelloCubic-RESCUE", COL_WHITE, COL_BLACK, 1);
  tftDrawText(6, 80, "IP   192.168.4.1", COL_WHITE, COL_BLACK, 1);
  tftDrawText(6, 96, "WEB  http://192.168.4.1", COL_WHITE, COL_BLACK, 1);

  if (s_flashOk) {
    tftDrawText(6, 112, "FLASH 16MB OK", COL_GREEN, COL_BLACK, 1);
  } else {
    tftDrawText(6, 112, "FLASH SIZE ERR", COL_RED, COL_BLACK, 1);
  }

  char buf[40];
  snprintf(buf, sizeof(buf), "RUN  %s", s_running);
  tftDrawText(6, 128, buf, COL_YELLOW, COL_BLACK, 1);
  snprintf(buf, sizeof(buf), "OTHER %s", s_other);
  tftDrawText(6, 144, buf, COL_GREY, COL_BLACK, 1);
  tftDrawText(6, 160, "OTA  READY", COL_GREEN, COL_BLACK, 1);
  tftFillRect(6, 176, 228, 1, COL_GREY);
}

static void drawFooter() {
  if (!s_ready) return;
  tftFillRect(0, 184, 240, 56, COL_BLACK);

  char line[40];
  uint32_t kb = ESP.getFreeHeap() / 1024;
  uint32_t sec = millis() / 1000;
  uint32_t hh = sec / 3600;
  uint32_t mm = (sec / 60) % 60;
  uint32_t ss = sec % 60;

  snprintf(line, sizeof(line), "HEAP %luKB", (unsigned long)kb);
  tftDrawText(6, 192, line, COL_WHITE, COL_BLACK, 1);
  snprintf(line, sizeof(line), "UP   %02lu:%02lu:%02lu", (unsigned long)hh,
           (unsigned long)mm, (unsigned long)ss);
  tftDrawText(6, 208, line, COL_WHITE, COL_BLACK, 1);
}

void displayInit(bool apOk, bool flashOk, uint32_t flashSize,
                 const char *runningLabel, const char *otherLabel) {
  s_apOk = apOk;
  s_flashOk = flashOk;
  s_flashSize = flashSize;
  snprintf(s_running, sizeof(s_running), "%s", runningLabel ? runningLabel : "?");
  snprintf(s_other, sizeof(s_other), "%s", otherLabel ? otherLabel : "?");

  pinMode(TFT_DC_PIN, OUTPUT);
  pinMode(TFT_RST_PIN, OUTPUT);
  digitalWrite(TFT_DC_PIN, HIGH);
  digitalWrite(TFT_RST_PIN, HIGH);

  // Backlight off first, then turn it on after the panel is initialized.
  ledcSetup(0, 5000, 8);
  ledcAttachPin(TFT_BL_PIN, 0);
  ledcWrite(0, 0);

  SPI.end();
  SPI.begin(TFT_SCLK_PIN, TFT_MISO_PIN, TFT_MOSI_PIN, -1);
  SPI.beginTransaction(SPISettings(40000000, MSBFIRST, SPI_MODE3));

  digitalWrite(TFT_RST_PIN, HIGH);
  delay(5);
  digitalWrite(TFT_RST_PIN, LOW);
  delay(20);
  digitalWrite(TFT_RST_PIN, HIGH);
  delay(150);

  // Vendor ST7789 initialization sequence captured from the stock firmware.
  tftCmd(0x11); delay(120);
  tftCmd(0x36); tftData(0x00);
  tftCmd(0x3A); tftData(0x05);
  tftCmd(0xB2); tftData(0x1F); tftData(0x1F); tftData(0x00); tftData(0x33); tftData(0x33);
  tftCmd(0xB7); tftData(0x00);
  tftCmd(0xBB); tftData(0x3F);
  tftCmd(0xC0); tftData(0x2C);
  tftCmd(0xC2); tftData(0x01);
  tftCmd(0xC3); tftData(0x0D);
  tftCmd(0xC4); tftData(0x20);
  tftCmd(0xC6); tftData(0x13);
  tftCmd(0xD0); tftData(0xA4); tftData(0xA1);
  tftCmd(0xD6); tftData(0xA1);
  tftCmd(0xE0);
  tftData(0xF0); tftData(0x03); tftData(0x09); tftData(0x03); tftData(0x03);
  tftData(0x10); tftData(0x2D); tftData(0x43); tftData(0x3F); tftData(0x33);
  tftData(0x0D); tftData(0x0E); tftData(0x29); tftData(0x32);
  tftCmd(0xE1);
  tftData(0xF0); tftData(0x0C); tftData(0x10); tftData(0x0E); tftData(0x0E);
  tftData(0x0A); tftData(0x2D); tftData(0x33); tftData(0x45); tftData(0x3A);
  tftData(0x14); tftData(0x19); tftData(0x31); tftData(0x37);
  tftCmd(0xE4); tftData(0x1D); tftData(0x00); tftData(0x00);
  tftCmd(0x21);
  tftCmd(0x29);
  tftCmd(0x2A); tftData(0x00); tftData(0x00); tftData(0x00); tftData(0xEF);
  tftCmd(0x2B); tftData(0x00); tftData(0x00); tftData(0x00); tftData(0xEF);
  tftCmd(0x2C);

  s_madctl = madctlForRotation(s_rotation);
  tftMadtl(s_madctl);

  drawStaticScreen();
  drawFooter();

  SPI.endTransaction();
  ledcWrite(0, s_brightness);
}

void displayUpdate() {
  if (!s_ready) return;
  SPI.beginTransaction(SPISettings(40000000, MSBFIRST, SPI_MODE3));
  drawFooter();
  SPI.endTransaction();
}

void displaySetRotation(uint8_t r) {
  s_rotation = r % 6;
  if (!s_ready) return;
  SPI.beginTransaction(SPISettings(40000000, MSBFIRST, SPI_MODE3));
  s_madctl = madctlForRotation(s_rotation);
  tftMadtl(s_madctl);
  drawStaticScreen();
  drawFooter();
  SPI.endTransaction();
}

void displaySetMadctl(uint8_t m) {
  s_madctl = m;
  if (!s_ready) return;
  SPI.beginTransaction(SPISettings(40000000, MSBFIRST, SPI_MODE3));
  tftMadtl(s_madctl);
  drawStaticScreen();
  drawFooter();
  SPI.endTransaction();
}

void displaySetBrightness(uint8_t b) {
  s_brightness = b;
  ledcWrite(0, s_brightness);
}

uint8_t displayGetRotation() { return s_rotation; }
uint8_t displayGetMadctl() { return s_madctl; }
uint8_t displayGetBrightness() { return s_brightness; }
bool displayIsReady() { return s_ready; }

#else

void displayInit(bool, bool, uint32_t, const char *, const char *) {}
void displayUpdate() {}
void displaySetRotation(uint8_t) {}
void displaySetBrightness(uint8_t) {}
uint8_t displayGetRotation() { return 0; }
uint8_t displayGetMadctl() { return 0; }
uint8_t displayGetBrightness() { return 0; }
bool displayIsReady() { return false; }

#endif
