#pragma once

// ---------------------------------------------------------------------------
// User-configurable settings for the HelloCubic V2 rescue firmware.
// Keep the AP/HTTP credentials local; change them before long-term use.
// ---------------------------------------------------------------------------

#define FW_NAME            "HelloCubic-V2-RESCUE"
#define FW_VERSION         "1.5.2"

// Wi-Fi AP (WPA2; password must be 8..63 characters)
#define AP_SSID            "HelloCubic-RESCUE"
#define AP_PASSWORD        "change-me-please"

// HTTP Basic Auth for the web UI and OTA endpoint
#define WEB_USER           "admin"
#define WEB_PASSWORD       "change-me-please"

// Raw full-flash dump server port and path (protected by a per-boot token
// that is shown on the authenticated home page).
#define DUMP_PORT          81
#define DUMP_PATH          "/flash.bin"

// Expected physical flash size of the HelloCubic V2 (ESP32-WROOM-32E-16M).
// 16 MiB = 16777216 bytes.  The stock app image header advertises 4 MiB,
// so we do NOT use ESP.getFlashChipSize() for this.  At runtime the firmware
// asks spi_flash_get_chip_size() for the real chip size and only exposes the
// expected value as a sanity check.
#define EXPECTED_FLASH_SIZE 0x1000000UL

// Minimal ST7789 status display.  Pins are from static reverse-engineering
// of the stock firmware; they are not wired to the rescue network stack.
// The cube has a reflector assembly, so the correct direct-view LCD image is
// intentionally upside down.  No software 180-degree rotation is applied.
// DISPLAY_ROTATION is retained only as status metadata; the rotation API does
// not apply a second software transform on this hardware.
#define ENABLE_DISPLAY     1
#define TFT_SCLK_PIN       21
#define TFT_MISO_PIN       13
#define TFT_MOSI_PIN       22
#define TFT_DC_PIN         19
#define TFT_RST_PIN        23
#define TFT_BL_PIN         25
#define DISPLAY_ROTATION   4
#define DISPLAY_BRIGHTNESS 200

// GPIO25 is the LCD backlight (LEDC channel 0) when ENABLE_DISPLAY is on.
#define ENABLE_HEARTBEAT   0
#define HEARTBEAT_PIN      25

#if ENABLE_DISPLAY && ENABLE_HEARTBEAT
#error "ENABLE_DISPLAY and ENABLE_HEARTBEAT both use GPIO25"
#endif

// Serial logging (only useful if UART0 is later exposed by soldering).
#define ENABLE_SERIAL_LOG  1
