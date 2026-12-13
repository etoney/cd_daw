#!/usr/bin/env bash
# Installs the Crucible pkg on the CI Mac as a person would (a quarantined download) and checks the app.
set -euo pipefail
PKG="$1"
xattr -w com.apple.quarantine "0081;00000000;Safari;" "$PKG"
sudo installer -pkg "$PKG" -target / -verboseR
A="/Applications/CDMC Crucible.app"
[ -x "$A/Contents/MacOS/CDMC Crucible" ] || { echo "::error::CDMC Crucible.app isn't in /Applications"; exit 1; }
codesign --verify --deep --strict "$A"
spctl --assess --type execute -vv "$A" || echo "::warning::Gatekeeper doesn't accept the app (not notarized?)"
echo "installed: $(defaults read "$A/Contents/Info" CFBundleShortVersionString)"
