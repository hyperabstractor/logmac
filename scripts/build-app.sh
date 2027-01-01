#!/bin/bash
# Builds build/LogMac.app from the SwiftPM package.
set -euo pipefail
cd "$(dirname "$0")/.."

# Some standalone macOS 27 toolchains ship the SwiftUI macros in the SDK
# interface but omit the compiler plug-in. Use their bundled 26 SDK in that case.
tools=/Library/Developer/CommandLineTools
if [[ "$(xcrun --find swift)" == "$tools/usr/bin/swift" &&
      "$(xcrun --sdk macosx --show-sdk-version)" == 27.* &&
      ! -e "$tools/usr/lib/swift/host/plugins/libSwiftUIMacros.dylib" &&
      -d "$tools/SDKs/MacOSX26.sdk" ]]; then
    swift build -c release --sdk "$tools/SDKs/MacOSX26.sdk"
else
    swift build -c release
fi
APP=build/LogMac.app
# Quit the running copy so a following `open` launches the new build.
pkill -x LogMac || true
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS"
cp .build/release/LogMac "$APP/Contents/MacOS/"
cp Resources/Info.plist "$APP/Contents/"
codesign --force --sign - "$APP"
echo "Built $APP"
