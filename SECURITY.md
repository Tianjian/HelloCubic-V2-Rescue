# Security notes

This is a **local rescue firmware**, not an internet-facing service.

- The AP and HTTP Basic credentials live in `src/config.h` (git-ignored).
  Do not use the example placeholders on a device others can reach.
- Port 80 is plain HTTP.  Do not port-forward or expose it to the internet.
- The full-flash dump on port 81 contains Wi-Fi credentials, NVS, calibration
  and device-specific data.  It is protected by the Web Basic Auth plus a
  per-boot token shown on the authenticated home page, but it should still be
  treated as sensitive.  Never commit or publish a dump.
- The firmware does not include stock binaries, device dumps, MAC addresses or
  site-specific Wi-Fi credentials.
- The bootloader has no automatic OTA rollback.  Keep a valid image in the
  other slot and a UART0 recovery path.

If you find a vulnerability, please open a private security advisory on GitHub
rather than filing a public issue with exploit details.
