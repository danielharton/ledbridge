#!/bin/sh
# Starts an X11 screen (:9), a Wayland screen inside another one (:10) and the simulated Bluetooth.
set -eu
apt-get -qq update >/dev/null
DEBIAN_FRONTEND=noninteractive apt-get -qq install -y --no-install-recommends xvfb openbox weston \
    xdotool imagemagick dbus-daemon python3-gi >/tmp/install.log 2>&1 || {
    cat /tmp/install.log
    exit 1
}
mkdir -p /shared/run /shared/screenshots
chmod 700 /shared/run
export XDG_RUNTIME_DIR=/shared/run
start() { nohup "$@" >>/tmp/screen.log 2>&1 & }
for display in 9 10; do
    start Xvfb ":$display" -screen 0 1100x800x24 -ac -nolisten tcp
done
sleep 2
DISPLAY=:9 start openbox
# Weston's own invisible screen has no mouse or keyboard, which GTK 3 cannot stand.
DISPLAY=:10 start weston --backend=x11-backend.so --use-pixman --width=1100 --height=800 \
    --socket=wayland-9 --idle-time=0
start python3 /shared/test/fake_bluez.py /shared/run/bluetooth /shared/strip.log
sleep 3
if ! [ -S /shared/run/wayland-9 ] || ! [ -e /shared/strip.log ]; then
    cat /tmp/screen.log
    exit 1
fi
