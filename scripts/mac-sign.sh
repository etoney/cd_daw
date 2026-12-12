#!/usr/bin/env bash
# Signs the app with your Developer ID and notarizes it, so it opens on any Mac with no warning.
#   bash scripts/mac-sign.sh "<path to Castle Danger DAW.app>" <out.zip>
# Secrets (the same as cd_mix_system): MACOS_CERT_APP_P12, MACOS_CERT_PASSWORD; to notarize also
# NOTARY_KEY_P8, NOTARY_KEY_ID, NOTARY_ISSUER_ID. Without them the app is ad-hoc signed only.
set -euo pipefail
APP="$1"; OUT="$2"
ENT="$(cd "$(dirname "$0")/.." && pwd)/app/CastleDangerDAW.entitlements"
if [ -z "${MACOS_CERT_APP_P12:-}" ]; then
  echo "::warning::No Apple signing secrets: the app is ad-hoc signed, so macOS asks before the first open."
  codesign --force --deep -s - "$APP"
  ditto -c -k --sequesterRsrc --keepParent "$APP" "$OUT"
  exit 0
fi
KC="$RUNNER_TEMP/cdd-signing.keychain-db"; KCPW=$(openssl rand -hex 16)
security create-keychain -p "$KCPW" "$KC"
security set-keychain-settings -lut 3600 "$KC"
security unlock-keychain -p "$KCPW" "$KC"
echo "$MACOS_CERT_APP_P12" | base64 --decode > "$RUNNER_TEMP/app.p12"
security import "$RUNNER_TEMP/app.p12" -k "$KC" -P "$MACOS_CERT_PASSWORD" -T /usr/bin/codesign
rm -f "$RUNNER_TEMP/app.p12"
security set-key-partition-list -S apple-tool:,apple: -s -k "$KCPW" "$KC" >/dev/null
security list-keychains -d user -s "$KC" $(security list-keychains -d user | tr -d '"')
ID=$(security find-identity -v -p codesigning "$KC" | awk -F'"' '/Developer ID Application/{print $2; exit}')
[ -n "$ID" ] || { echo "::error::no Developer ID Application identity in MACOS_CERT_APP_P12"; exit 1; }
echo "Signing as $ID"
xattr -cr "$APP"
codesign --force --options runtime --timestamp --entitlements "$ENT" --sign "$ID" "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"
ditto -c -k --sequesterRsrc --keepParent "$APP" "$OUT"
if [ -n "${NOTARY_KEY_P8:-}" ]; then
  KEY="$RUNNER_TEMP/notary.p8"; echo "$NOTARY_KEY_P8" | base64 --decode > "$KEY"
  xcrun notarytool submit "$OUT" --key "$KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER_ID" --wait --timeout 30m --output-format json | tee notary.json
  STATUS=$(python3 -c "import json; print(json.load(open('notary.json'))['status'])")
  if [ "$STATUS" != "Accepted" ]; then
    ID2=$(python3 -c "import json; print(json.load(open('notary.json'))['id'])")
    xcrun notarytool log "$ID2" --key "$KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER_ID" || true
    rm -f "$KEY"; exit 1
  fi
  rm -f "$KEY"
  xcrun stapler staple "$APP"
  xcrun stapler validate "$APP"
  rm -f "$OUT"; ditto -c -k --sequesterRsrc --keepParent "$APP" "$OUT"
  spctl --assess --type execute -vv "$APP"
else
  echo "::warning::Signed but not notarized (NOTARY_KEY_P8 / NOTARY_KEY_ID / NOTARY_ISSUER_ID missing)."
fi
