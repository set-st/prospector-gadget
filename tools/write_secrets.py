"""Writes include/secrets.h for a CI build from environment variables.

Values come from GitHub Actions secrets (WIFI_SSID, WIFI_PASSWORD, OTA_PASSWORD).
When a value is missing (e.g. a pull request from a fork) the placeholder stays, so the
firmware still compiles; such a build is not meant to run on a device.
The fallback hotspot is always open: AP_PASSWORD is empty.
"""
import os
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TEMPLATE = ROOT / "include" / "secrets.example.h"
TARGET = ROOT / "include" / "secrets.h"

VALUES = {
    "WIFI_SSID": os.environ.get("WIFI_SSID"),
    "WIFI_PASSWORD": os.environ.get("WIFI_PASSWORD"),
    "OTA_PASSWORD": os.environ.get("OTA_PASSWORD"),
    "AP_PASSWORD": "",
}


def c_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main() -> None:
    text = TEMPLATE.read_text(encoding="utf-8")
    for name, value in VALUES.items():
        if value is None:
            print(f"warning: {name} not set, keeping the placeholder")
            continue
        text, count = re.subn(
            rf'(#define\s+{name}\s+)"[^"]*"', lambda m: m.group(1) + c_string(value), text, count=1
        )
        assert count == 1, name
    TARGET.write_text(text, encoding="utf-8")
    print(f"wrote {TARGET.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
