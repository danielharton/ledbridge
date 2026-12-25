#!/bin/bash
# Runs the client until window.py is done: start.sh package|AppImage|Flatpak|tar.gz ARCH
# x11|wayland LANGUAGE
set -eu
file=$(ls /shared/packages/LedBridge-*-linux-"$2".tar.gz)
name=$(basename "${file%.tar.gz}")
HOME=$(mktemp -d)
export HOME LANG=$4 DBUS_SYSTEM_BUS_ADDRESS=unix:path=/shared/run/bluetooth NO_AT_BRIDGE=1
settings="$HOME/.config/ledbridge-client"
[ "$1" = Flatpak ] && settings="$HOME/.var/app/com.lupbyte.ledbridge/config/ledbridge-client"
mkdir -p "$settings"
echo '{"strip":{"name":"LEDBLE-01-FA4E","password":"A1234567"}}' >"$settings/settings.json"
if [ "$3" = x11 ]; then
    export DISPLAY=:9
else
    export XDG_RUNTIME_DIR=/shared/run WAYLAND_DISPLAY=wayland-9
fi
case $1 in
package) client=/usr/bin/ledbridge-client ;;
Flatpak) client="dbus-run-session -- flatpak run com.lupbyte.ledbridge" ;;
tar.gz)
    tar -C "$HOME" -xzf "$file"
    client="$HOME/$name/bin/ledbridge-client"
    ;;
AppImage)
    client="/shared/packages/$name.AppImage"
    export APPIMAGE_EXTRACT_AND_RUN=1
    ;;
esac
# shellcheck disable=SC2086
setsid $client >"$HOME/log" 2>&1 &
pid=$!
while kill -0 "$pid" 2>/dev/null; do
    if ! [ -e /shared/using ]; then
        kill -- "-$pid"
        wait "$pid" || true
        exit
    fi
    sleep 0.2
done
echo "The client ended by itself:"
cat "$HOME/log"
