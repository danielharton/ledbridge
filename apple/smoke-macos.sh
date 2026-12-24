#!/bin/sh
# Unpacks the app, opens it in both languages and checks that it keeps running.
# Usage: smoke-macos.sh app.zip folder-for-screenshots
set -e
work=$(mktemp -d)
out=$2
mkdir -p "$out"
ditto -x -k "$1" "$work"
for language in en ro; do
    # Started by LaunchServices, or macOS would hold the terminal responsible for using Bluetooth.
    open -n "$work/LED Bridge.app" --args -AppleLanguages "($language)"
    sleep 8
    pgrep -lf "$work/LED Bridge.app"
    screencapture -x "$out/macos-$(uname -m)-$language.png" || echo "No screenshot"
    pkill -f "$work/LED Bridge.app"
    sleep 1
done
