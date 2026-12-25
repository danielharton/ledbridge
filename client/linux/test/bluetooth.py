"""Runs the Bluetooth code of the client against fake_bluez.py: bluetooth.py LEDBRIDGETESTS"""

import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time

NAME = "LEDBLE-01-FA4E"

with tempfile.TemporaryDirectory() as folder:
    bus, log = os.path.join(folder, "bus"), pathlib.Path(folder, "log")
    environment = {**os.environ, "DBUS_SYSTEM_BUS_ADDRESS": "unix:path=" + bus}

    def run(*arguments):
        r = subprocess.run([sys.argv[1], *arguments], env=environment, text=True, timeout=60,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        print(r.stdout)
        return r

    r = run("strip", NAME)
    assert r.returncode and "Bluetooth is off or missing" in r.stdout

    here = os.path.dirname(os.path.abspath(__file__))
    bluez = subprocess.Popen([sys.executable, os.path.join(here, "fake_bluez.py"), bus, str(log)],
                             start_new_session=True)
    try:
        while not log.exists():
            assert bluez.poll() is None
            time.sleep(0.05)

        assert not run("strip", NAME, "A1234567", "#ff0050", "#0000ff").returncode
        lines = log.read_text().split()
        login = [line for line in lines if line.startswith("2a02a1234567")]
        assert len(login) == 1 and login[0].endswith("af"), lines
        lines.remove(login[0])
        assert lines == ["ready", "connected", "7eff040100ffff00ef", "7eff0503ff0050ffef",
                         "7eff05030000ffffef", "disconnected"], lines

        r = run("strip", "?")
        assert not r.returncode and NAME in r.stdout and "Headphones" not in r.stdout
        r = run("strip", "LEDBLE-01-0000")
        assert r.returncode and "Cannot find LEDBLE-01-0000" in r.stdout

        r = run("phone")
        assert r.stdout.count("paired: ") == 1 and "paired: Test phone" in r.stdout
        assert r.stdout.count('Bluetooth Test phone: 200 {"power":true}') == 2
        assert log.read_text().count("phone: GET /v1/state HTTP/1.1") == 2
    finally:
        os.killpg(bluez.pid, signal.SIGKILL)  # Its D-Bus daemon too.
print("PASS: strip and phone over Bluetooth")
