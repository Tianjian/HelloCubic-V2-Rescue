# ST7789 status display

## What the screen shows

The firmware draws a compact status page:

- `HelloCubic V2`
- `RESCUE <version>`
- AP state, SSID, IP and Web URL
- Flash-size check
- Running slot / other slot
- Free heap and uptime

The AP/Web startup happens before `displayInit()`.  A display failure is
reported in `/api/status` (`display.enabled`, `display.ready`) but never
blocks the rescue network.

## Orientation and the reflector

The cube has a **reflector assembly**.  The final direct-view LCD image is
intentionally upside down, with **left/right unchanged**; this is the
hardware-confirmed v1.5.2 orientation.  Do **not** add another 180-degree
rotation on top of it.  See the two previews in `assets/`.

The firmware leaves the ST7789 `MADCTL` register at `0x00` (RGB).  The panel
has a native 180-degree orientation, so the drawing primitives apply a
**horizontal flip** (`SW_FLIP_HORIZONTAL = true`) to cancel that axis and
produce the required top/bottom-only inversion.  Changing the ST7789 MX/MY
bits did not produce the expected rotation on the tested panel, so the
compensation is done in software.  The `/api/display?rotation=` parameter is
retained only as status/metadata; it does not apply a second transform.

## SPI and initialization

- SPI mode: **SPI_MODE3** (TFT_eSPI uses mode 3 for ST7789).
- SPI clock: 40 MHz.
- Color: RGB565, RGB order (`MADCTL 0x00`).
- Backlight: GPIO25, LEDC channel 0, 5 kHz, 8-bit.
- Default brightness: 200.
- `CS` is not used.

The initialization sequence is the ST7789 vendor sequence used by the stock
firmware.  A mode-0 bus gave a black screen on the test unit; mode 3 worked.

## API

All display endpoints require the Web Basic Auth:

```bash
# brightness, 0..255
curl -u admin:YOUR_WEB_PASSWORD -X POST \
  'http://192.168.4.1/api/display?brightness=200'
```

`rotation=0..5` and `madctl=0..255` remain as hardware-debug parameters.
They should not be needed for normal use.
