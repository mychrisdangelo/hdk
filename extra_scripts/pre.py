#!/usr/bin/env python3
"""Bake build-time settings into the firmware: WiFi credentials and the API token (from .env / tools/tb.py).

Values are passed as C string literals made only of octal escapes, so any character (quotes, spaces, $,
backslashes) survives the shell and the compiler unchanged, and secrets aren't readable at a glance in
verbose build logs. This script never prints them."""

import os

Import("env")


def c_string(value: str) -> str:
    return '"' + "".join(f"\\{b:03o}" for b in value.encode("utf-8")) + '"'


def main() -> None:
    flags = []
    for key in ("TIDBYT_WIFI_SSID", "TIDBYT_WIFI_PASSWORD", "TIDBYT_TOKEN", "TIDBYT_REMOTE_URL"):
        value = os.environ.get(key) or ""
        flags.append(f"-D{key}='{c_string(value)}'")
        print(f"pre.py: {key} {'set' if value else 'empty'}")
    env.Append(CCFLAGS=flags, CPPDEFINES=["-DNO_GFX", "-DNO_FAST_FUNCTIONS"])


main()
