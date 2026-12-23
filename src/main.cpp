/*
 * HelloCubic V2 rescue + status-display firmware
 *
 * Purpose:
 *   - Accept stock Web OTA from the original firmware (Arduino-ESP32 1.0.6).
 *   - Bring up a standalone WPA2 AP + web server first; the display and other
 *     non-network peripherals must never prevent network recovery.
 *   - Serve a full physical-flash dump (V2 expected 16 MiB; size is detected
 *     at runtime) for backup and accept app-only OTA.
 *   - Show AP, slot, flash, heap and uptime information on the ST7789.
 *
 * The TFT is initialized only after the rescue AP/HTTP server is up.  The
 * cube has a reflector assembly, so the LCD image is intentionally upside
 * down; no software 180-degree rotation is used.  The firmware does not touch
 * the IMU, LittleFS, partition table or bootloader.
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <esp_spi_flash.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <mbedtls/sha256.h>

#include "config.h"
#include "display.h"

static WebServer httpServer(80);
static WiFiServer dumpServer(DUMP_PORT);

static String g_dumpToken;

static uint8_t g_flashBuf[4096] __attribute__((aligned(4)));
static uint8_t g_partTableBuf[0xC00] __attribute__((aligned(4)));
static uint8_t g_verifyBuf[4096] __attribute__((aligned(4)));

static uint32_t g_detectedFlashSize = 0;
static uint32_t g_flashSize = EXPECTED_FLASH_SIZE;
static bool g_flashSizeOk = false;

static bool g_otaAuthorized = false;
static bool g_otaSawUpload = false;
static bool g_otaOk = false;
static String g_otaError;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static String makeBootToken() {
  char buf[17];
  uint64_t r = ((uint64_t)esp_random() << 32) | (uint64_t)esp_random();
  snprintf(buf, sizeof(buf), "%016llX", (unsigned long long)r);
  return String(buf);
}

static bool requireAuth() {
  if (!httpServer.authenticate(WEB_USER, WEB_PASSWORD)) {
    httpServer.requestAuthentication();
    return false;
  }
  return true;
}

static bool getQueryParam(const String &url, const String &name, String &value) {
  int q = url.indexOf('?');
  if (q < 0) return false;
  String qs = url.substring(q + 1);
  int start = 0;
  while (start < qs.length()) {
    int amp = qs.indexOf('&', start);
    if (amp < 0) amp = qs.length();
    String pair = qs.substring(start, amp);
    int eq = pair.indexOf('=');
    if (eq > 0) {
      if (pair.substring(0, eq) == name) {
        value = pair.substring(eq + 1);
        return true;
      }
    }
    start = amp + 1;
  }
  return false;
}

static const char *appPartitionLabel() {
  const esp_partition_t *p = esp_ota_get_running_partition();
  return p ? p->label : "?";
}

static String fixedText(const char *s, size_t maxLen) {
  size_t n = 0;
  while (n < maxLen && s[n] != '\0') n++;
  if (n > 32) n = 32;
  char buf[33];
  memcpy(buf, s, n);
  buf[n] = '\0';
  return String(buf);
}

static const esp_partition_t *otaSlot(int slot) {
  return esp_partition_find_first(
      ESP_PARTITION_TYPE_APP,
      slot == 0 ? ESP_PARTITION_SUBTYPE_APP_OTA_0 : ESP_PARTITION_SUBTYPE_APP_OTA_1,
      NULL);
}

static const esp_partition_t *otherOtaSlot() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (!running) return NULL;
  const esp_partition_t *p0 = otaSlot(0);
  const esp_partition_t *p1 = otaSlot(1);
  if (p0 && p0->address != running->address) return p0;
  if (p1 && p1->address != running->address) return p1;
  return NULL;
}

static bool getAppDesc(const esp_partition_t *p, esp_app_desc_t *desc) {
  if (!p) return false;
  return esp_ota_get_partition_description(p, desc) == ESP_OK;
}

// Manual on-flash image validation.  esp_image_verify() is a bootloader
// symbol and is not linked into the Arduino application, so we check the
// image header/segment bounds and the appended SHA-256 ourselves.
static bool verifyAppImage(const esp_partition_t *p) {
  if (!p) return false;

  uint8_t hdr[24];
  if (spi_flash_read(p->address, hdr, sizeof(hdr)) != ESP_OK) return false;
  if (hdr[0] != 0xE9) return false;
  uint8_t nseg = hdr[1];
  if (nseg == 0 || nseg > 16) return false;
  bool hashAppended = (hdr[23] & 1) != 0;

  uint32_t off = 24;
  for (uint8_t i = 0; i < nseg; i++) {
    if (off + 8 > p->size) return false;
    uint8_t sh[8];
    if (spi_flash_read(p->address + off, sh, sizeof(sh)) != ESP_OK) return false;
    uint32_t len = ((uint32_t)sh[4]) | ((uint32_t)sh[5] << 8) |
                   ((uint32_t)sh[6] << 16) | ((uint32_t)sh[7] << 24);
    if (len == 0 || len > p->size - off - 8) return false;
    off += 8 + len;
    if (off > p->size) return false;
  }

  uint32_t pad = (16 - (off & 15)) & 15;
  uint32_t blockEnd = off + (pad ? pad : 16);
  uint32_t imageEnd = blockEnd + (hashAppended ? 32 : 0);
  if (imageEnd > p->size) return false;

  if (!hashAppended) return true;

  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  if (mbedtls_sha256_starts_ret(&ctx, 0) != 0) {
    mbedtls_sha256_free(&ctx);
    return false;
  }

  uint32_t hashLen = imageEnd - 32;
  uint32_t pos = 0;
  while (pos < hashLen) {
    size_t chunk = (hashLen - pos > sizeof(g_verifyBuf)) ? sizeof(g_verifyBuf) : (hashLen - pos);
    if (spi_flash_read(p->address + pos, g_verifyBuf, chunk) != ESP_OK) {
      mbedtls_sha256_free(&ctx);
      return false;
    }
    if (mbedtls_sha256_update_ret(&ctx, g_verifyBuf, chunk) != 0) {
      mbedtls_sha256_free(&ctx);
      return false;
    }
    pos += chunk;
  }

  uint8_t digest[32];
  if (mbedtls_sha256_finish_ret(&ctx, digest) != 0) {
    mbedtls_sha256_free(&ctx);
    return false;
  }
  mbedtls_sha256_free(&ctx);

  uint8_t expected[32];
  if (spi_flash_read(p->address + imageEnd - 32, expected, sizeof(expected)) != ESP_OK) return false;
  return memcmp(digest, expected, sizeof(digest)) == 0;
}

static void appendAppSlotJson(String &s, const esp_partition_t *p) {
  if (!p) {
    s += "null";
    return;
  }
  s += "{\"label\":\"";
  s += p->label;
  s += "\",\"address\":";
  s += String((unsigned long)p->address);
  s += ",\"size\":";
  s += String((unsigned long)p->size);

  esp_app_desc_t desc;
  if (getAppDesc(p, &desc)) {
    s += ",\"project\":\"";
    s += fixedText(desc.project_name, sizeof(desc.project_name));
    s += "\",\"app_version\":\"";
    s += fixedText(desc.version, sizeof(desc.version));
    s += "\"";
  } else {
    s += ",\"project\":null,\"app_version\":null";
  }
  s += "}";
}

// ---------------------------------------------------------------------------
// Web UI
// ---------------------------------------------------------------------------

static void handleRoot() {
  if (!requireAuth()) return;

  String ip = WiFi.softAPIP().toString();
  String page;
  page.reserve(3000);
  page += "<!doctype html><html lang='en'><head><meta charset='utf-8'>";
  page += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  page += "<title>HelloCubic V2 Rescue</title>";
  page += "<style>body{font-family:sans-serif;max-width:760px;margin:24px auto;padding:0 14px;line-height:1.5}";
  page += "code,pre{background:#eee;padding:2px 5px;border-radius:4px}";
  page += "a.btn{display:inline-block;padding:10px 16px;background:#2563eb;color:#fff;text-decoration:none;border-radius:6px;margin:6px 0}";
  page += "button{padding:8px 16px} .warn{color:#9a2a2a;font-weight:bold}</style></head><body>";
  page += "<h1>HelloCubic V2 Rescue Firmware</h1>";
  page += "<p>Version: <code>";
  page += FW_VERSION;
  page += "</code> &nbsp; Running partition: <code>";
  page += appPartitionLabel();
  page += "</code></p>";
  page += "<p>Detected flash: <code>";
  page += String((unsigned long)g_flashSize);
  page += "</code> bytes (expected <code>";
  page += String((unsigned long)EXPECTED_FLASH_SIZE);
  page += "</code>). Full dump size: <code>";
  page += String((unsigned long)g_flashSize);
  page += "</code> bytes.</p>";
  if (!g_flashSizeOk) {
    page += "<p class='warn'>Flash size does not match the expected HelloCubic V2 value; do not proceed until this is understood.</p>";
  }
  page += "<p>AP: <code>";
  page += AP_SSID;
  page += "</code> at <code>http://";
  page += ip;
  page += "/</code></p>";
  page += "<p>API: <a href='/api/status'>/api/status</a> &middot; ";
  page += "<a href='/api/partitions'>/api/partitions</a> &middot; ";
  page += "<a href='/api/flash/sha256'>/api/flash/sha256</a></p>";
  const esp_partition_t *otherSlot = otherOtaSlot();
  esp_app_desc_t otherDesc;
  bool otherValid = getAppDesc(otherSlot, &otherDesc);
  page += "<p>Other OTA slot: <code>";
  page += otherSlot ? otherSlot->label : "none";
  page += "</code>";
  if (otherValid) {
    page += " &middot; ";
    page += fixedText(otherDesc.project_name, sizeof(otherDesc.project_name));
    page += " / ";
    page += fixedText(otherDesc.version, sizeof(otherDesc.version));
  }
  page += "</p>";

  page += "<h2>1. Backup the whole flash first</h2>";
  page += "<p>Download the full physical-flash image and verify its size and SHA-256 before flashing anything else. Expected V2 size: <code>";
  page += String((unsigned long)EXPECTED_FLASH_SIZE);
  page += "</code> bytes.</p>";
  page += "<p><a class='btn' href='http://";
  page += ip;
  page += ":";
  page += String(DUMP_PORT);
  page += DUMP_PATH;
  page += "?token=";
  page += g_dumpToken;
  page += "'>Download full flash</a></p>";
  page += "<p>Dump token for this boot: <code>";
  page += g_dumpToken;
  page += "</code></p>";
  page += "<p>If the full download fails, partial downloads are supported:<br><code>";
  page += "http://";
  page += ip;
  page += ":";
  page += String(DUMP_PORT);
  page += DUMP_PATH;
  page += "?token=";
  page += g_dumpToken;
  page += "&amp;start=0&amp;len=1048576</code></p>";

  page += "<h2>2. Boot into the other OTA slot</h2>";
  if (otherSlot && otherValid) {
    page += "<p>Other slot: <code>";
    page += otherSlot->label;
    page += "</code> &mdash; ";
    page += fixedText(otherDesc.project_name, sizeof(otherDesc.project_name));
    page += " / ";
    page += fixedText(otherDesc.version, sizeof(otherDesc.version));
    page += "</p>";
    page += "<p class='warn'>Switching changes the active app and reboots. If the other slot contains the original stock app, this rescue page will not be available there; you would need to upload the rescue firmware through that app's OTA to return.</p>";
    page += "<form method='POST' action='/api/boot-slot' onsubmit=\"return confirm('Reboot into the other OTA slot?');\">";
    page += "<input type='hidden' name='slot' value='other'>";
    page += "<button type='submit'>Boot other OTA slot</button></form>";
  } else {
    page += "<p>No valid other OTA app was found.</p>";
  }

  page += "<h2>3. Upload an app image (OTA)</h2>";
  page += "<p class='warn'>Warning: a custom image that does not boot cannot be recovered over Wi-Fi. Without UART access, brick risk is real.</p>";
  page += "<form method='POST' action='/update' enctype='multipart/form-data'>";
  page += "<input type='file' name='firmware' accept='.bin' required> ";
  page += "<button type='submit'>Upload</button></form>";
  page += "<p>Accepts the stock V3.2.19EN.bin (to restore stock) or a custom app .bin. Only the app slot is written; LittleFS is not touched.</p>";
  page += "<p>Web credentials: <code>";
  page += WEB_USER;
  page += "</code> (Basic Auth; password is the one configured in the firmware build).</p>";
  page += "<h2>4. Status display</h2>";
  page += "<p>The onboard ST7789 shows the rescue status. Rotation 4 is the mirrored portrait used behind the cube prism; 0-5 are available. Brightness is 0-255.</p>";
  page += "<form method='POST' action='/api/display'>";
  page += "Rotation <input type='number' name='rotation' min='0' max='5' value='";
  page += String((int)displayGetRotation());
  page += "'> Brightness <input type='number' name='brightness' min='0' max='255' value='";
  page += String((int)displayGetBrightness());
  page += "'> <button type='submit'>Set display</button></form>";
  page += "</body></html>";

  httpServer.sendHeader("Cache-Control", "no-store");
  httpServer.send(200, "text/html", page);
}

static void handleStatus() {
  if (!requireAuth()) return;

  String s;
  s.reserve(1600);
  s += "{";
  s += "\"firmware\":\"";
  s += FW_NAME;
  s += "\",\"version\":\"";
  s += FW_VERSION;
  s += "\",";
  s += "\"chip\":\"ESP32\",\"chip_revision\":";
  s += String((int)ESP.getChipRevision());
  s += ",\"sdk\":\"";
  s += String(ESP.getSdkVersion());
  s += "\",";
  s += "\"physical_flash_size\":";
  s += String((unsigned long)g_flashSize);
  s += ",\"expected_flash_size\":";
  s += String((unsigned long)EXPECTED_FLASH_SIZE);
  s += ",\"flash_size_ok\":";
  s += (g_flashSizeOk ? "true" : "false");
  s += ",\"dump_size\":";
  s += String((unsigned long)g_flashSize);
  s += ",\"running_partition\":\"";
  s += appPartitionLabel();
  s += "\",";
  s += "\"heap_free\":";
  s += String((unsigned long)ESP.getFreeHeap());
  s += ",\"uptime_ms\":";
  s += String((unsigned long)millis());
  s += ",\"mac\":\"";
  s += WiFi.softAPmacAddress();
  s += "\",\"ap_ip\":\"";
  s += WiFi.softAPIP().toString();
  s += "\",";
  s += "\"ap_ssid\":\"";
  s += AP_SSID;
  s += "\",";
  s += "\"pins\":{\"tft_sclk\":21,\"tft_miso\":13,\"tft_mosi\":22,\"tft_dc\":19,\"tft_rst\":23,\"tft_cs\":-1,\"tft_bl\":25,\"i2c_sda\":18,\"i2c_scl\":5},";
  s += "\"display\":{\"enabled\":";
  s += ENABLE_DISPLAY ? "true" : "false";
  s += ",\"ready\":";
  s += displayIsReady() ? "true" : "false";
  s += ",\"rotation\":";
  s += String((int)displayGetRotation());
  s += ",\"brightness\":";
  s += String((int)displayGetBrightness());
  s += ",\"madctl\":";
  s += String((int)displayGetMadctl());
  s += "},";
  s += "\"ota0\":";
  appendAppSlotJson(s, otaSlot(0));
  s += ",\"ota1\":";
  appendAppSlotJson(s, otaSlot(1));
  s += "}";
  httpServer.sendHeader("Cache-Control", "no-store");
  httpServer.send(200, "application/json", s);
}

static void handlePartitions() {
  if (!requireAuth()) return;
  if (spi_flash_read(0x8000, g_partTableBuf, sizeof(g_partTableBuf)) != ESP_OK) {
    httpServer.send(500, "text/plain", "flash read failed");
    return;
  }

  String s;
  s.reserve(2048);
  s += "{\"partitions\":[";
  bool first = true;
  for (int i = 0; i < 95; i++) {
    uint8_t *e = g_partTableBuf + (i * 32);
    if (e[0] != 0xAA || e[1] != 0x50) break;
    uint8_t type = e[2];
    uint8_t subtype = e[3];
    uint32_t off = ((uint32_t)e[4]) | ((uint32_t)e[5] << 8) | ((uint32_t)e[6] << 16) | ((uint32_t)e[7] << 24);
    uint32_t size = ((uint32_t)e[8]) | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16) | ((uint32_t)e[11] << 24);
    char label[17];
    memcpy(label, e + 12, 16);
    label[16] = 0;

    if (!first) s += ",";
    first = false;
    s += "{\"label\":\"";
    s += label;
    s += "\",\"type\":\"";
    s += (type == ESP_PARTITION_TYPE_APP) ? "app" : ((type == ESP_PARTITION_TYPE_DATA) ? "data" : "other");
    s += "\",\"subtype\":";
    s += String((int)subtype);
    s += ",\"offset\":";
    s += String((unsigned long)off);
    s += ",\"size\":";
    s += String((unsigned long)size);
    s += "}";
  }
  s += "]}";
  httpServer.sendHeader("Cache-Control", "no-store");
  httpServer.send(200, "application/json", s);
}

static void handleFlashSha256() {
  if (!requireAuth()) return;

  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  if (mbedtls_sha256_starts_ret(&ctx, 0) != 0) {
    mbedtls_sha256_free(&ctx);
    httpServer.send(500, "text/plain", "sha256 init failed");
    return;
  }

  uint32_t pos = 0;
  while (pos < g_flashSize) {
    size_t chunk = (g_flashSize - pos > sizeof(g_verifyBuf)) ? sizeof(g_verifyBuf) : (g_flashSize - pos);
    if (spi_flash_read(pos, g_verifyBuf, chunk) != ESP_OK) {
      mbedtls_sha256_free(&ctx);
      httpServer.send(500, "text/plain", "flash read failed");
      return;
    }
    if (mbedtls_sha256_update_ret(&ctx, g_verifyBuf, chunk) != 0) {
      mbedtls_sha256_free(&ctx);
      httpServer.send(500, "text/plain", "sha256 update failed");
      return;
    }
    pos += chunk;
  }

  uint8_t digest[32];
  if (mbedtls_sha256_finish_ret(&ctx, digest) != 0) {
    mbedtls_sha256_free(&ctx);
    httpServer.send(500, "text/plain", "sha256 finish failed");
    return;
  }
  mbedtls_sha256_free(&ctx);

  char hex[65];
  for (size_t i = 0; i < sizeof(digest); i++) {
    snprintf(hex + i * 2, 3, "%02x", digest[i]);
  }
  hex[64] = '\0';
  httpServer.sendHeader("Cache-Control", "no-store");
  httpServer.send(200, "text/plain", String(hex));
}

static void handleUpdatePage() {
  if (!requireAuth()) return;
  String page = "<!doctype html><html><head><meta charset='utf-8'><title>Rescue OTA</title></head><body>";
  page += "<h1>Rescue OTA</h1><p><a href='/'>Back</a></p>";
  page += "<form method='POST' action='/update' enctype='multipart/form-data'>";
  page += "<input type='file' name='firmware' accept='.bin' required> <button>Upload</button></form>";
  page += "</body></html>";
  httpServer.send(200, "text/html", page);
}

static void handleOtaUpload() {
  HTTPUpload &up = httpServer.upload();

  if (up.status == UPLOAD_FILE_START) {
    g_otaAuthorized = httpServer.authenticate(WEB_USER, WEB_PASSWORD);
    g_otaSawUpload = true;
    g_otaOk = false;
    g_otaError = "";
    if (!g_otaAuthorized) {
      g_otaError = "unauthorized";
      return;
    }
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      g_otaError = "Update.begin failed";
      #if ENABLE_SERIAL_LOG
        Update.printError(Serial);
      #endif
      return;
    }
    #if ENABLE_SERIAL_LOG
      Serial.println("OTA upload started");
    #endif
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!g_otaAuthorized || g_otaError.length() > 0) return;
    if (Update.write(up.buf, up.currentSize) != up.currentSize) {
      g_otaError = "Update.write failed";
      #if ENABLE_SERIAL_LOG
        Update.printError(Serial);
      #endif
      return;
    }
  } else if (up.status == UPLOAD_FILE_END) {
    if (!g_otaAuthorized || g_otaError.length() > 0) return;
    if (!Update.end(true)) {
      g_otaError = "Update.end failed";
      #if ENABLE_SERIAL_LOG
        Update.printError(Serial);
      #endif
    } else {
      g_otaOk = true;
      #if ENABLE_SERIAL_LOG
        Serial.println("OTA upload finished OK");
      #endif
    }
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    g_otaError = "upload aborted";
  }
}

static void handleOtaDone() {
  if (!httpServer.authenticate(WEB_USER, WEB_PASSWORD)) {
    httpServer.requestAuthentication();
    return;
  }

  bool ok = g_otaSawUpload && g_otaAuthorized && g_otaOk && !Update.hasError();
  g_otaSawUpload = false;
  g_otaOk = false;
  httpServer.sendHeader("Connection", "close");
  if (ok) {
    httpServer.send(200, "text/plain", "OTA OK. Rebooting...");
    delay(1000);
    ESP.restart();
  } else {
    String msg = "OTA FAILED";
    if (g_otaError.length() > 0) {
      msg += ": ";
      msg += g_otaError;
    }
    httpServer.send(500, "text/plain", msg);
  }
}

static void handleBootSlot() {
  if (!requireAuth()) return;

  const esp_partition_t *target = otherOtaSlot();
  if (!target) {
    httpServer.send(500, "text/plain", "no other OTA slot");
    return;
  }

  esp_app_desc_t desc;
  if (!getAppDesc(target, &desc)) {
    httpServer.send(409, "text/plain", "other slot has no valid app description");
    return;
  }
  if (!verifyAppImage(target)) {
    httpServer.send(409, "text/plain", "other slot app image verification failed");
    return;
  }

  String okMsg;
  okMsg += "other slot ";
  okMsg += target->label;
  okMsg += " is valid: ";
  okMsg += fixedText(desc.project_name, sizeof(desc.project_name));
  okMsg += " / ";
  okMsg += fixedText(desc.version, sizeof(desc.version));

  // ?dry=1 validates only; it does not change otadata or reboot.
  if (httpServer.hasArg("dry") && httpServer.arg("dry") == "1") {
    httpServer.send(200, "text/plain", okMsg);
    return;
  }

  esp_err_t err = esp_ota_set_boot_partition(target);
  if (err != ESP_OK) {
    String msg = "esp_ota_set_boot_partition failed: ";
    msg += String((int)err);
    httpServer.send(500, "text/plain", msg);
    return;
  }

  okMsg += ". Rebooting...";
  httpServer.sendHeader("Connection", "close");
  httpServer.send(200, "text/plain", okMsg);
  delay(1000);
  ESP.restart();
}

static void handleDisplay() {
  if (!requireAuth()) return;

  bool changed = false;
  if (httpServer.hasArg("rotation")) {
    long r = httpServer.arg("rotation").toInt();
    if (r < 0 || r > 5) {
      httpServer.send(400, "text/plain", "rotation must be 0..5");
      return;
    }
    displaySetRotation((uint8_t)r);
    changed = true;
  }
  if (httpServer.hasArg("madctl")) {
    String v = httpServer.arg("madctl");
    char *endp = NULL;
    unsigned long m = strtoul(v.c_str(), &endp, 0);
    if (endp == v.c_str() || *endp != '\0' || m > 255) {
      httpServer.send(400, "text/plain", "madctl must be 0..255");
      return;
    }
    displaySetMadctl((uint8_t)m);
    changed = true;
  }
  if (httpServer.hasArg("brightness")) {
    long b = httpServer.arg("brightness").toInt();
    if (b < 0 || b > 255) {
      httpServer.send(400, "text/plain", "brightness must be 0..255");
      return;
    }
    displaySetBrightness((uint8_t)b);
    changed = true;
  }
  if (!changed) {
    httpServer.send(400, "text/plain", "no rotation/brightness");
    return;
  }
  httpServer.sendHeader("Cache-Control", "no-store");
  httpServer.send(200, "text/plain", "display updated");
}

static void handleNotFound() {
  httpServer.send(404, "text/plain", "not found");
}

// ---------------------------------------------------------------------------
// Raw flash dump server (port 81, per-boot token)
// ---------------------------------------------------------------------------

static void sendSimple(WiFiClient &c, int code, const String &body) {
  c.print("HTTP/1.1 ");
  c.print(code);
  c.print(" ");
  c.print(code == 200 ? "OK" : (code == 403 ? "Forbidden" : (code == 404 ? "Not Found" : "Bad Request")));
  c.print("\r\nContent-Type: text/plain\r\nContent-Length: ");
  c.print(body.length());
  c.print("\r\nConnection: close\r\n\r\n");
  c.print(body);
  c.stop();
}

static void handleDumpClient(WiFiClient &client) {
  client.setTimeout(1500);

  String reqLine = client.readStringUntil('\n');
  reqLine.trim();
  // Drain headers.
  while (true) {
    String h = client.readStringUntil('\n');
    h.trim();
    if (h.length() == 0) break;
    if (!client.connected() && !client.available()) break;
  }

  if (!reqLine.startsWith("GET ")) {
    sendSimple(client, 400, "bad request");
    return;
  }

  int sp = reqLine.indexOf(' ', 4);
  String url = (sp > 0) ? reqLine.substring(4, sp) : reqLine.substring(4);
  int q = url.indexOf('?');
  String path = (q >= 0) ? url.substring(0, q) : url;

  String token;
  if (!getQueryParam(url, "token", token) || token != g_dumpToken) {
    sendSimple(client, 403, "forbidden");
    return;
  }
  if (path != DUMP_PATH) {
    sendSimple(client, 404, "not found");
    return;
  }

  uint32_t startOff = 0;
  uint32_t length = g_flashSize;
  String v;
  if (getQueryParam(url, "start", v)) {
    char *endp = NULL;
    unsigned long x = strtoul(v.c_str(), &endp, 0);
    if (endp == v.c_str() || *endp != '\0' || x >= g_flashSize) {
      sendSimple(client, 400, "bad start");
      return;
    }
    startOff = (uint32_t)x;
  }
  if (getQueryParam(url, "len", v)) {
    char *endp = NULL;
    unsigned long x = strtoul(v.c_str(), &endp, 0);
    if (endp == v.c_str() || *endp != '\0' || x == 0) {
      sendSimple(client, 400, "bad len");
      return;
    }
    length = (uint32_t)x;
  }
  // spi_flash_read() is safest with a 4-byte aligned destination/offset.
  if ((startOff & 3) != 0 || (length & 3) != 0) {
    sendSimple(client, 400, "start/len must be 4-byte aligned");
    return;
  }
  if (length > g_flashSize - startOff) length = g_flashSize - startOff;

  client.print("HTTP/1.1 200 OK\r\n");
  client.print("Content-Type: application/octet-stream\r\n");
  client.print("Content-Length: ");
  client.print(length);
  client.print("\r\n");
  client.print("Content-Disposition: attachment; filename=\"HelloCubic-V2-flash.bin\"\r\n");
  client.print("Connection: close\r\n\r\n");

  uint32_t off = startOff;
  uint32_t remaining = length;
  bool ok = true;
  while (remaining > 0 && ok) {
    size_t chunk = (remaining > sizeof(g_flashBuf)) ? sizeof(g_flashBuf) : remaining;
    if (spi_flash_read(off, g_flashBuf, chunk) != ESP_OK) {
      ok = false;
      break;
    }
    size_t sent = 0;
    while (sent < chunk) {
      size_t w = client.write(g_flashBuf + sent, chunk - sent);
      if (w == 0) {
        delay(1);
        if (!client.connected()) {
          ok = false;
          break;
        }
      } else {
        sent += w;
      }
      yield();
    }
    off += chunk;
    remaining -= chunk;
  }

  delay(10);
  client.stop();
}

// ---------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------

void setup() {
  #if ENABLE_SERIAL_LOG
    Serial.begin(115200);
    delay(100);
    Serial.println();
    Serial.println("HelloCubic V2 rescue firmware booting");
  #endif

  g_dumpToken = makeBootToken();

  g_detectedFlashSize = (uint32_t)spi_flash_get_chip_size();
  if (g_detectedFlashSize > 0) {
    g_flashSize = g_detectedFlashSize;
  }
  g_flashSizeOk = (g_detectedFlashSize == EXPECTED_FLASH_SIZE);

  // Do not save the rescue AP credentials into NVS.
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  IPAddress ip(192, 168, 4, 1);
  IPAddress gw(192, 168, 4, 1);
  IPAddress sn(255, 255, 255, 0);
  WiFi.softAPConfig(ip, gw, sn);
  bool apOk = WiFi.softAP(AP_SSID, AP_PASSWORD, 1, 0, 4);
  #if ENABLE_SERIAL_LOG
    Serial.print("softAP: ");
    Serial.println(apOk ? "OK" : "FAILED");
    Serial.print("AP IP: ");
    Serial.println(WiFi.softAPIP().toString());
    Serial.print("token: ");
    Serial.println(g_dumpToken);
  #endif

  // Keep AP alive even if mDNS fails.
  MDNS.begin("hellocubic-rescue");
  MDNS.addService("http", "tcp", 80);

  httpServer.on("/", handleRoot);
  httpServer.on("/update", HTTP_GET, handleUpdatePage);
  httpServer.on("/update", HTTP_POST, handleOtaDone, handleOtaUpload);
  httpServer.on("/api/status", handleStatus);
  httpServer.on("/api/partitions", handlePartitions);
  httpServer.on("/api/flash/sha256", handleFlashSha256);
  httpServer.on("/api/boot-slot", HTTP_POST, handleBootSlot);
  httpServer.on("/api/display", HTTP_POST, handleDisplay);
  httpServer.onNotFound(handleNotFound);
  httpServer.begin();
  dumpServer.begin();

  // Bring up the status display only after the rescue AP/HTTP service is up.
  // If display initialization were to fail, the rescue network is already alive.
  #if ENABLE_DISPLAY
    const esp_partition_t *displayOtherSlot = otherOtaSlot();
    displayInit(apOk, g_flashSizeOk, g_flashSize, appPartitionLabel(),
                displayOtherSlot ? displayOtherSlot->label : "none");
  #endif

  // Mark the OTA app valid only after the network/HTTP rescue service is up.
  // If the stock bootloader has rollback enabled and this app failed before
  // reaching this point, a reset would roll back to the previous app.
  // On bootloaders without rollback support this is a harmless no-op.
  if (apOk) {
    esp_ota_mark_app_valid_cancel_rollback();
  }

  #if ENABLE_HEARTBEAT
    pinMode(HEARTBEAT_PIN, OUTPUT);
  #endif
}

void loop() {
  httpServer.handleClient();
  WiFiClient c = dumpServer.available();
  if (c) {
    handleDumpClient(c);
  }
  #if ENABLE_DISPLAY
    static unsigned long lastDisplay = 0;
    if (millis() - lastDisplay >= 2000) {
      lastDisplay = millis();
      displayUpdate();
    }
  #endif
  #if ENABLE_HEARTBEAT
    static unsigned long lastBeat = 0;
    if (millis() - lastBeat > 500) {
      lastBeat = millis();
      digitalWrite(HEARTBEAT_PIN, !digitalRead(HEARTBEAT_PIN));
    }
  #endif
  delay(1);
}
