#!/bin/sh
# Prepares the Swift package and, where XcodeGen is installed, LedBridge.xcodeproj.
set -e
cd "$(dirname "$0")"
cp ../protocol/data/families.json Core/Sources/LedBridgeCore/families.json
if command -v xcodegen >/dev/null; then
    xcodegen generate
fi
