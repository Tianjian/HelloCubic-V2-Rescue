# Changelog

## v1.5.2 - 2026-12-23

- Apply the hardware-confirmed reflector orientation: 180 degrees clockwise
  from v1.5.1, which fixes the remaining left/right axis.
- Drawing primitives use a horizontal flip to compensate the panel's native
  180-degree orientation; no additional 180-degree rotation is applied.
- Confirmed by the owner on the physical device.

## v1.5.1 - 2026-12-23

- Keep the reflector's top/bottom inversion but fix the left/right axis:
  software vertical flip only; no 180-degree rotation.
- Corrects the left/right reversal introduced by the v1.5.0 plain 180-degree
  panel orientation.

## v1.5.0 - 2026-12-23

- Removed the software 180-degree display rotation.  The reflector assembly
  requires the direct LCD image to be upside down.
- Kept ST7789 SPI mode 3, RGB color order (MADCTL 0x00) and LEDC backlight.
- Added the raw `madctl` diagnostic parameter to `/api/display`.
- Verified AP/Web, status JSON, flash SHA-256 and brightness on hardware.

## v1.4.0 - 2026-12-22

- First working status display after switching the ST7789 from SPI mode 0 to
  mode 3.
- Added software 180-degree rotation.  **This was wrong for the reflector
  assembly and was removed in v1.5.0.**

## v1.3.0 - 2026-12-22

- Added display orientation/color bring-up diagnostics.
- No software rotation; useful intermediate build only.

## v1.2.x - 2026-12-22

- Initial ST7789 status screen and `/api/display`.

## v1.1.0 - 2026-12-21

- Boot-slot validation/switch and whole-flash SHA-256 endpoint.

## v1.0.0 - 2026-12-21

- Initial network-first rescue firmware: AP, Web UI, full-flash dump and
  app-only OTA.
