#!/usr/bin/env bash
# Crucible's own installer for macOS: a .pkg that puts "CDMC Crucible.app" (already signed and notarized by
# scripts/mac-sign.sh) in /Applications, and Crucible's own Overlord (the MCP server that lets Claude run it),
# connected to the Claude app.
#   bash installer/mac/build-pkg.sh "<path to CDMC Crucible.app>" <version> <out.pkg> [<staged Overlord folder>]
# (installer/overlord/stage.sh macos makes the Overlord folder; without it the pkg has the app alone)
# Signed with "Developer ID Installer" when MACOS_CERT_INSTALLER_P12 (+ MACOS_CERT_PASSWORD) is set, then notarized
# with the NOTARY_* secrets. Without the installer certificate the pkg is unsigned and macOS warns before opening it.
set -euo pipefail
APP="$1"; VER="$2"; OUT="$3"; OVER="${4:-}"
HERE="$(cd "$(dirname "$0")" && pwd)"; REPO="$(cd "$HERE/../.." && pwd)"
B="$(mktemp -d)"; mkdir -p "$B/root/Applications" "$B/res" "$B/pkgs"
ditto "$APP" "$B/root/Applications/CDMC Crucible.app"
cp "$HERE/welcome.html" "$HERE/conclusion.html" "$B/res/"
cp "$REPO/LICENSE" "$B/res/license.txt"
# install exactly in /Applications, not wherever an older copy happens to be
pkgbuild --analyze --root "$B/root" "$B/comp.plist" >/dev/null
/usr/libexec/PlistBuddy -c "Set :0:BundleIsRelocatable false" "$B/comp.plist"
pkgbuild --root "$B/root" --component-plist "$B/comp.plist" --identifier com.castledanger.crucible.app \
         --version "$VER" --install-location / "$B/pkgs/crucible.pkg" >/dev/null
# Crucible's Overlord: its code and a universal uv, set up for the person at the screen; then Claude's settings
OUTLINE='<line choice="crucible"/>'; CHOICES=''; REFS=''
if [ -n "$OVER" ]; then
  OV=$(sed -nE 's/^version = "([^"]+)"/\1/p' "$OVER/pyproject.toml" | head -1)
  mkdir -p "$B/root-ov/Library/Application Support/Castle Danger" "$B/scripts-ov" "$B/scripts-claude"
  ditto "$OVER" "$B/root-ov/Library/Application Support/Castle Danger/Crucible Overlord"
  cp "$REPO/installer/overlord/mac/postinstall-overlord" "$B/scripts-ov/postinstall"
  cp "$REPO/installer/overlord/mac/postinstall-claude" "$B/scripts-claude/postinstall"
  cp "$REPO/installer/overlord/mac/connect-claude.js" "$B/scripts-claude/"
  chmod +x "$B/scripts-ov/postinstall" "$B/scripts-claude/postinstall"
  pkgbuild --root "$B/root-ov" --scripts "$B/scripts-ov" --identifier com.castledanger.crucible.overlord \
           --version "$OV" --install-location / "$B/pkgs/overlord.pkg" >/dev/null
  pkgbuild --nopayload --scripts "$B/scripts-claude" --identifier com.castledanger.crucible.claude \
           --version "$OV" "$B/pkgs/claude.pkg" >/dev/null
  OUTLINE+='<line choice="overlord"/><line choice="claude"/>'
  CHOICES='<choice id="overlord" title="Overlord (lets Claude mix in Crucible)" description="Crucible&apos;s own Overlord: installs its Python and libraries for you (needs the internet; without it, its first start finishes this)." start_selected="true"><pkg-ref id="com.castledanger.crucible.overlord"/></choice>
    <choice id="claude" title="Connect to Claude" description="Adds Crucible to the Claude app&apos;s settings (a copy of them is kept first). Quit and reopen Claude afterwards." start_selected="true"><pkg-ref id="com.castledanger.crucible.claude"/></choice>'
  REFS="<pkg-ref id=\"com.castledanger.crucible.overlord\" version=\"$OV\" onConclusion=\"none\">overlord.pkg</pkg-ref>
    <pkg-ref id=\"com.castledanger.crucible.claude\" version=\"$OV\" onConclusion=\"none\">claude.pkg</pkg-ref>"
fi
cat > "$B/distribution.xml" <<XML
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>CDMC Crucible $VER</title>
    <organization>com.castledanger</organization>
    <welcome file="welcome.html" mime-type="text/html"/>
    <license file="license.txt"/>
    <conclusion file="conclusion.html" mime-type="text/html"/>
    <options customize="allow" require-scripts="false" hostArchitectures="arm64,x86_64" rootVolumeOnly="true"/>
    <domains enable_localSystem="true"/>
    <volume-check><allowed-os-versions><os-version min="11.0"/></allowed-os-versions></volume-check>
    <installation-check script="claudeCheck()"/>
    <script><![CDATA[
    function claudeCheck() {
      // no Claude app: a warning, and the install goes on (Crucible works on its own; the connection is set up anyway)
      var home = system.env.HOME || '';
      if (system.files.fileExistsAtPath('/Applications/Claude.app') || (home && system.files.fileExistsAtPath(home + '/Applications/Claude.app'))) return true;
      my.result.type = 'Warning';
      my.result.title = 'The Claude app isn\'t installed';
      my.result.message = 'Crucible works on its own, but Claude can only mix in Crucible through the Claude desktop app. Get it from claude.ai/download and install it, then quit and reopen Claude after installing Crucible.';
      return false;
    }
    ]]></script>
    <choices-outline>$OUTLINE</choices-outline>
    <choice id="crucible" title="CDMC Crucible" description="The stem processing tool, in Applications." enabled="false"><pkg-ref id="com.castledanger.crucible.app"/></choice>
    $CHOICES
    <pkg-ref id="com.castledanger.crucible.app" version="$VER" onConclusion="none">crucible.pkg</pkg-ref>
    $REFS
</installer-gui-script>
XML
SIGN=()
if [ -n "${MACOS_CERT_INSTALLER_P12:-}" ]; then
  KC="$RUNNER_TEMP/cdd-installer.keychain-db"; KCPW=$(openssl rand -hex 16)
  security create-keychain -p "$KCPW" "$KC"; security set-keychain-settings -lut 3600 "$KC"; security unlock-keychain -p "$KCPW" "$KC"
  echo "$MACOS_CERT_INSTALLER_P12" | base64 --decode > "$RUNNER_TEMP/inst.p12"
  security import "$RUNNER_TEMP/inst.p12" -k "$KC" -P "$MACOS_CERT_PASSWORD" -T /usr/bin/productbuild -T /usr/bin/productsign
  rm -f "$RUNNER_TEMP/inst.p12"
  security set-key-partition-list -S apple-tool:,apple: -s -k "$KCPW" "$KC" >/dev/null
  security list-keychains -d user -s "$KC" $(security list-keychains -d user | tr -d '"')
  ID=$(security find-identity -v "$KC" | awk -F'"' '/Developer ID Installer/{print $2; exit}')
  [ -n "$ID" ] || { echo "::error::no Developer ID Installer identity in MACOS_CERT_INSTALLER_P12"; exit 1; }
  SIGN=(--sign "$ID" --keychain "$KC" --timestamp)
else
  echo "::warning::MACOS_CERT_INSTALLER_P12 isn't set in this repo: the Crucible installer is unsigned, so macOS warns before opening it."
fi
productbuild --distribution "$B/distribution.xml" --resources "$B/res" --package-path "$B/pkgs" ${SIGN[@]+"${SIGN[@]}"} "$OUT"
if [ ${#SIGN[@]} -gt 0 ]; then
  pkgutil --check-signature "$OUT"
  if [ -n "${NOTARY_KEY_P8:-}" ]; then
    KEY="$RUNNER_TEMP/notary.p8"; echo "$NOTARY_KEY_P8" | base64 --decode > "$KEY"
    xcrun notarytool submit "$OUT" --key "$KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER_ID" --wait --timeout 30m --output-format json | tee "$B/notary.json"
    STATUS=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1]))['status'])" "$B/notary.json")
    rm -f "$KEY"
    [ "$STATUS" = "Accepted" ] || { echo "::error::notarization of the installer: $STATUS"; exit 1; }
    xcrun stapler staple "$OUT" && xcrun stapler validate "$OUT"
  fi
fi
rm -rf "$B"
ls -la "$OUT"
