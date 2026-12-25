"""Clicks the blue button of the client and waits until the strip turns blue: window.py NAME x11|wayland"""

import os
import pathlib
import re
import subprocess
import sys
import time

WIDTH, SIZE = 1100, 14
BLUE = b"\x00\x00\xff" * SIZE  # Red looks the same, one byte further.
name, kind = sys.argv[1:]
display = ":9" if kind == "x11" else ":10"
shared = pathlib.Path("/shared")
picture = shared / "screenshots" / (re.sub(r"\W+", "-", name) + "-" + kind + ".png")
log = shared / "strip.log"


def button():
    subprocess.run(["import", "-display", display, "-window", "root", str(picture)], check=True)
    pixels = subprocess.check_output(["convert", str(picture), "-depth", "8", "rgb:-"])
    rows = [pixels[i:i + WIDTH * 3] for i in range(0, len(pixels), WIDTH * 3)]
    for y in range(len(rows) - SIZE):
        for match in re.finditer(BLUE, rows[y]):
            x = match.start()
            if x % 3 == 0 and all(row[x:x + len(BLUE)] == BLUE for row in rows[y:y + SIZE]):
                return x // 3 + SIZE // 2, y + SIZE // 2
    return None


def received(what):
    return what in log.read_text().split("\n")


log.write_text("")
try:
    deadline = time.monotonic() + 40
    while time.monotonic() < deadline:
        lines = log.read_text().split("\n")
        place = button() if any(line.startswith("2a02a1234567") for line in lines) else None
        if place:
            # Weston only follows movements, starting from the corner.
            subprocess.run(["xdotool", "mousemove", "0", "0", "sleep", "0.3", "mousemove",
                            *map(str, place), "sleep", "0.3", "click", "1"],
                           env={**os.environ, "DISPLAY": display}, check=True)
            time.sleep(1.5)
            button()
            if received("7eff05030000ffffef"):
                print(f"{name} on {kind}: the strip turned blue")
                sys.exit(0)
        time.sleep(0.5)
    print(f"{name} on {kind}: FAILED, the strip received {lines}")
    sys.exit(1)
finally:
    (shared / "using").unlink()  # Tells start.sh to end the client.
