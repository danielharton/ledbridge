#!/bin/sh
# Installs an APK on the connected emulator, opens it in both languages and asks its API who it is.
# Usage: smoke.sh app.apk folder-for-screenshots
set -e
app=com.lupbyte.ledbridge
out=$2
mkdir -p "$out"
adb install -r -g "$1"
adb logcat -c
adb forward tcp:43330 tcp:43330
for language in en ro; do
    adb shell am force-stop $app
    adb shell cmd locale set-app-locales $app --user 0 --locales $language
    adb shell am start -W -n $app/.MainActivity
    sleep 10
    adb exec-out screencap -p >"$out/android-$language.png"
    adb shell pidof $app
done
if adb logcat -d -b crash | grep -A 30 "$app"; then
    echo "The app crashed"
    exit 1
fi
curl -sk --max-time 10 https://127.0.0.1:43330/v1/hello | grep '"app":"LedBridge"'
