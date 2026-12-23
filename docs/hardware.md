# Hardware notes

## Target

- **HelloCubic V2** (H2 / Settings V3.2.x family).
- ESP32-WROOM-32E, 16 MiB flash.
- 1.3-inch 240x240 ST7789 TFT.
- The tested unit had an SPI flash layout with two 3 MiB OTA app slots.

Do not flash this firmware on the V4/H4 hardware or on a non-16-MiB unit.

## Pin map

The pin map was derived from the stock firmware by static analysis.

| Signal | ESP32 GPIO | Notes |
| --- | ---: | --- |
| TFT SCLK | 21 | SPI clock |
| TFT MISO | 13 | none of the display commands need reads |
| TFT MOSI | 22 | SPI data |
| TFT DC | 19 | command/data |
| TFT RST | 23 | reset |
| TFT CS | - | not driven |
| TFT BL | 25 | LEDC channel 0, 5 kHz, 8-bit |
| MPU6050 SDA | 18 | unused by this firmware |
| MPU6050 SCL | 5 | unused by this firmware |

The LCD is a 240x240 ST7789 compatible panel.  It is initialized **after**
the AP and Web server are running.

## Flash layout

The build's `partitions_build.csv` is a **build-time size check**, not an
image to flash.  The tested device's stock layout is:

| Partition | Type | Offset | Size |
| --- | --- | ---: | ---: |
| nvs | data/nvs | `0x9000` | `0x5000` |
| otadata | data/ota | `0xE000` | `0x2000` |
| app0 | app/ota_0 | `0x10000` | `0x300000` |
| app1 | app/ota_1 | `0x310000` | `0x300000` |
| spiffs | data/spiffs | `0x610000` | `0x9E0000` |
| coredump | data/coredump | `0xFF0000` | `0x10000` |

The OTA path writes only an app image into the inactive app slot.  Never use
`esptool` with a merged flash image on this project.

## Power and recovery

USB-C is power-only on the unit examined.  ESP32 has no native USB; the
physical recovery path is UART0:

- TX = GPIO1, RX = GPIO3
- GPIO0 and EN for boot mode/reset
- Common ground

Use a **3.3 V** USB-TTL adapter.  When the board is powered from USB-C, do
not connect the adapter's 3V3 pin; always share ground.  Never apply 5 V to
ESP32 IO pins.

The stock bootloader does not enable automatic OTA rollback; it only falls
back to the other slot when an image is invalid.  Keep a valid image in the
other slot.
