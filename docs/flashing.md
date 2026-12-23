# Build and flashing

## Build

```bash
cp src/config.example.h src/config.h
# Edit AP_PASSWORD and WEB_PASSWORD in src/config.h
pio run
```

The result is an **app-only** image:

```text
.pio/build/esp32dev/firmware.bin
```

The build uses the same Arduino-ESP32 1.0.6 framework as the vendor app and
checks the 3 MiB app-slot limit through `partitions_build.csv`.

## First installation

1. Boot the stock firmware and connect to its AP (`HelloCubic`).
2. Open `http://192.168.4.1/update`.
3. Upload the app-only `.bin`.
4. After the reboot, connect to the AP configured in `src/config.h`.

The stock uploader was unreliable over HTTP/1.1 on the test host.  The
successful method was HTTP/1.0:

```bash
curl --http1.0 -sS --max-time 300 \
  -F "firmware=@.pio/build/esp32dev/firmware.bin" \
  http://192.168.4.1/update
```

Use `scripts/flash_via_stock.sh` if you prefer.

**Never use `pio run -t upload`**: it would try to write a bootloader and
partition table.  The stock bootloader and the stock app in the other slot
must remain intact.

## Later upgrades

The rescue firmware's own `/update` also writes the inactive app slot.  It is
intended to accept the same app-only image.  Test this path before relying on
it in a recovery-critical situation.

## Backups

After connecting to the rescue AP:

```bash
curl -u admin:YOUR_WEB_PASSWORD http://192.168.4.1/api/status
curl -u admin:YOUR_WEB_PASSWORD http://192.168.4.1/api/partitions
curl -u admin:YOUR_WEB_PASSWORD http://192.168.4.1/api/flash/sha256
```

The authenticated home page exposes the per-boot dump token.  The raw dump is
on port 81:

```bash
curl -o flash.bin \
  'http://192.168.4.1:81/flash.bin?token=TOKEN_FROM_HOME_PAGE'
```

Check the dump size (16,777,216 bytes on the V2) and its SHA-256 against
`/api/flash/sha256` before trusting it.  A full dump contains Wi-Fi
credentials and NVS; do not commit or share it.

## Boot slots

`/api/boot-slot` validates the other app slot and either switches to it
(POST, reboot) or only validates with `dry=1`.  The stock bootloader has no
automatic OTA rollback.

## Recovery risk

If a new image fails before starting Wi-Fi/HTTP, the physical recovery path
is UART0.  The main board's USB-C is power-only.  See
[hardware.md](hardware.md).
