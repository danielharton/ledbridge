#!/bin/sh
# Builds for the simulator, opens the app in both languages and checks that it keeps running.
# Usage: smoke-ios.sh folder-for-screenshots
set -e
out=$1
id=com.lupbyte.ledbridge
mkdir -p "$out"
xcodebuild -quiet -project LedBridge.xcodeproj -scheme LedBridge-iOS -configuration Debug \
    -destination "generic/platform=iOS Simulator" -derivedDataPath build \
    ARCHS="$(uname -m)" ONLY_ACTIVE_ARCH=NO build
phone=$(xcrun simctl list devices available | sed -n 's/^ *iPhone.*(\([0-9A-F-]\{36\}\)).*/\1/p' | head -1)
xcrun simctl bootstatus "$phone" -b
xcrun simctl install "$phone" "build/Build/Products/Debug-iphonesimulator/LED Bridge.app"
for language in en ro; do
    xcrun simctl launch --terminate-running-process "$phone" $id -AppleLanguages "($language)"
    sleep 8
    xcrun simctl spawn "$phone" launchctl list | grep "$id"
    xcrun simctl io "$phone" screenshot "$out/ios-$language.png"
done
