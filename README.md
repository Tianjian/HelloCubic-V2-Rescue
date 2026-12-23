# HelloCubic V2 Rescue

[![PlatformIO build](https://github.com/Tianjian/HelloCubic-V2-Rescue/actions/workflows/build.yml/badge.svg)](https://github.com/Tianjian/HelloCubic-V2-Rescue/actions/workflows/build.yml)

Open-source rescue, OTA and status-display firmware for the **GeekMagic
HelloCubic V2** (ESP32, 16 MiB flash, 240x240 ST7789).

The firmware is designed as a safety net: it brings up a standalone AP and
web server **before** touching the display, so a display fault can never block
recovery.  It can back up the whole flash, report the OTA slots, accept
app-only OTA, switch between valid app slots, and show the important state on
the cube's screen.

## Motivation

GeekMagic does not publish the source code for this device.  Without it, the
device's functions, repair options and further development are tied to the
vendor's binary.  This project was therefore created without official source:
the circuitry and the original open-source
[HoloCubic](https://github.com/peng-zhihui/HoloCubic) hardware project were
analyzed with DeepSeek Harness, and the firmware was built on the open-source
ESP32/Arduino framework.

The goal is to give owners a rescue path, expose the information the hardware
already supports, and provide a clean base for further community development
— so the device's functionality is not locked to the vendor's firmware.  The
same open building blocks (ESP-IDF/Arduino, PlatformIO, ST7789 and the
HoloCubic ecosystem) make it possible to keep improving this hardware instead
of treating it as a closed appliance.

This is an independent, unofficial project.  It is not affiliated with or
endorsed by GeekMagic; HelloCubic and GeekMagic names remain the property of
their owners.

中文说明：[README.zh-CN.md](README.zh-CN.md)

## Status display

| Direct LCD (orientation preview) | Rotated preview of the reflector view |
| --- | --- |
| ![Direct LCD](docs/assets/screen-direct.jpg) | ![Upright preview](docs/assets/screen-upright-preview.jpg) |

**The LCD image is intentionally upside down, but left/right is not mirrored.**
The cube has a reflector assembly; the direct-view LCD must be flipped
top-to-bottom only, and the reflected image is what the user sees.  Do
**not** add a software 180-degree rotation.  The screenshots are orientation
previews; **v1.5.2** is the hardware-confirmed layout.

What is shown: firmware/version, AP state, SSID, IP, Web URL, flash size,
running slot, other slot, heap and uptime.

## Features

- WPA2 soft AP + Web UI with HTTP Basic authentication.
- ST7789 240x240 status display (SPI mode 3, RGB, LEDC backlight).
- **Network-first startup**: display initialization happens after AP/Web.
- Full physical flash dump on a separate port, protected by a per-boot token.
- On-device SHA-256 of the whole flash (16 MiB on the V2).
- App-only OTA to the inactive slot through `/update`.
- Boot-slot validation, dry-run and switching (`/api/boot-slot`).
- Partition table and slot metadata endpoints for diagnostics.

## Hardware

Target: **HelloCubic V2 only** (H2/V3.2.x), ESP32-WROOM-32E, 16 MiB flash.
Do not use this firmware on the V4/H4 hardware.

| Function | GPIO / note |
| --- | --- |
| TFT SCLK | 21 |
| TFT MISO | 13 |
| TFT MOSI | 22 |
| TFT DC | 19 |
| TFT RST | 23 |
| TFT CS | not used |
| TFT BL | 25 (LEDC channel 0) |
| MPU6050 SDA/SCL | 18 / 5 (not used by this firmware) |

The ST7789 is driven directly; the project does not depend on TFT_eSPI.
More detail: [docs/hardware.md](docs/hardware.md) and
[docs/display.md](docs/display.md).

## Build

Requirements: PlatformIO Core and the Espressif32 platform pinned in
`platformio.ini` (Arduino-ESP32 1.0.6).

```bash
git clone https://github.com/Tianjian/HelloCubic-V2-Rescue.git
cd HelloCubic-V2-Rescue

cp src/config.example.h src/config.h
# Edit src/config.h: choose your own AP and Web credentials.

pio run
# App image: .pio/build/esp32dev/firmware.bin
```

`src/config.h` is intentionally git-ignored.  The example uses placeholder
credentials; a firmware built with the old public default should not be used
on a device that is physically accessible to others.

No prebuilt binary is committed: build locally so your credentials are yours.

## Flash the firmware

The first flash goes through the **stock HelloCubic Web UI**:

1. Make the device enter its stock AP (`HelloCubic`, open, `192.168.4.1`).
2. Open `http://192.168.4.1/update` and upload the app-only `.bin`.
3. Wait for reboot, then connect to your rescue AP and open
   `http://192.168.4.1/`.

The stock uploader can be unreliable over HTTP/1.1.  The reliable CLI path
used on the test unit was `curl --http1.0`:

```bash
curl --http1.0 -sS --max-time 300 \
  -F "firmware=@.pio/build/esp32dev/firmware.bin" \
  http://192.168.4.1/update
```

Or use the helper:

```bash
scripts/flash_via_stock.sh .pio/build/esp32dev/firmware.bin
```

**Do not run `pio run -t upload`**.  The build's partition table is only a
link-time check; the OTA path writes the app image into the real vendor
layout and leaves app0/bootloader intact.  The detailed procedure and
recovery notes are in [docs/flashing.md](docs/flashing.md).

## API

Port 80 uses Basic auth (the credentials in `src/config.h`).  The flash dump
server is on port 81 with a per-boot token shown on the authenticated home
page.

| Endpoint | Method | Purpose |
| --- | --- | --- |
| `/` | GET | Home page, slot state, dump link, OTA form |
| `/api/status` | GET | Chip, flash, heap, AP, slot and display JSON |
| `/api/partitions` | GET | Raw partition table |
| `/api/flash/sha256` | GET | SHA-256 of the whole flash |
| `/api/boot-slot` | POST | Validate/switch to the other slot; `dry=1` validates only |
| `/api/display` | POST | `brightness=0..255`; `rotation`/`madctl` are debug parameters |
| `/update` | POST | App-only OTA, multipart field `firmware` |
| `http://192.168.4.1:81/flash.bin?token=...` | GET | Full flash dump (optional aligned `start`/`len`) |

`/api/display?rotation=` is retained as metadata; on this hardware the
display direction is fixed by the reflector.  The final v1.5.2 layout is
top/bottom inverted with left/right normal; it is the hardware-confirmed
orientation, with no additional 180-degree rotation.  `brightness` is real:
`0` is dark, `200`/`255` are bright.

## Safety and recovery

- The first transition (stock to rescue) and any later OTA are **app-only**.
  A firmware that fails before bringing up Wi-Fi/HTTP is not field-recoverable
  without UART0.  The project therefore keeps networking as the first step.
- Keep a valid stock image in the other slot.  There is no automatic OTA
  rollback in the stock bootloader; only an invalid image triggers fallback
  to the other slot.
- UART0 pads (GPIO1/3), GPIO0, EN and GND are the physical recovery path.
  Use 3.3 V TTL only, share GND, and never connect 5 V signals.
- Never publish a full flash dump: it contains Wi-Fi credentials, NVS and
  device-specific data.  See [SECURITY.md](SECURITY.md).

## Repository layout

```text
src/        firmware source (main.cpp, display.cpp, fonts, config example)
docs/       hardware, display, flashing and screenshot notes
scripts/    small build/flash helpers
.github/    CI build workflow
```

## License

MIT.  See [LICENSE](LICENSE).  HelloCubic/GeekMagic names and any stock
firmware remain the property of their owners; this project includes no stock
firmware images.
