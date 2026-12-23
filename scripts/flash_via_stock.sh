#!/usr/bin/env bash
# Upload an app-only image through the stock HelloCubic Web OTA.
# Usage: scripts/flash_via_stock.sh path/to/firmware.bin [host]
set -euo pipefail

BIN="${1:?usage: $0 path/to/firmware.bin [192.168.4.1]}"
HOST="${2:-192.168.4.1}"

if [[ ! -f "$BIN" ]]; then
  echo "not a file: $BIN" >&2
  exit 2
fi

echo "Uploading $BIN to http://$HOST/update (HTTP/1.0)"
curl --http1.0 -sS --max-time 300 \
  -F "firmware=@${BIN}" \
  "http://${HOST}/update"
