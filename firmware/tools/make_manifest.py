#!/usr/bin/env python3
"""Generate manifest.json for pull-OTA and print the release steps.

Usage:
  python3 tools/make_manifest.py <firmware.bin> <version> <version_code>
  e.g. python3 tools/make_manifest.py .pio/build/esp32-s3-n16r8/firmware.bin 2.1.0 210

version_code must match FW_VERSION_CODE in include/config.h for that build
and be greater than the running firmware's, or devices will skip it.
Then create a GitHub Release on sunxuadmin/esp32-p186-led tagged v<version>
with firmware.bin and manifest.json as assets. Devices fetch
releases/latest/download/manifest.json, so the newest release must always
carry both assets.
"""
import hashlib
import json
import sys
from pathlib import Path

REPO = "sunxuadmin/esp32-p186-led"


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    fw = Path(sys.argv[1])
    version, version_code = sys.argv[2], int(sys.argv[3])
    data = fw.read_bytes()
    manifest = {
        "version": version,
        "version_code": version_code,
        "url": f"https://github.com/{REPO}/releases/download/v{version}/firmware.bin",
        "sha256": hashlib.sha256(data).hexdigest(),
        "size": len(data),
    }
    out = fw.parent / "manifest.json"
    out.write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"wrote {out}")
    print(json.dumps(manifest, indent=2))
    print(f"\nRelease: tag v{version} on {REPO}, assets: firmware.bin + manifest.json")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
