#!/usr/bin/env bash
# Lays out Crucible's Overlord for an installer: its code, a lock file of the exact library versions it was
# tested with, the start script and uv (universal on macOS).
#   bash installer/overlord/stage.sh macos|windows <out folder>
set -euo pipefail
OS="$1"; O="$2"
HERE="$(cd "$(dirname "$0")" && pwd)"; REPO="$(cd "$HERE/../.." && pwd)"
rm -rf "$O"; mkdir -p "$O/bin"
cp -R "$REPO/overlord/src" "$REPO/overlord/pyproject.toml" "$REPO/overlord/README.md" "$O/"
find "$O/src" -name __pycache__ -prune -exec rm -rf {} +
URL="https://github.com/astral-sh/uv/releases/${UV_VERSION:+download/$UV_VERSION}"; [ -n "${UV_VERSION:-}" ] || URL="https://github.com/astral-sh/uv/releases/latest/download"
t=$(mktemp -d)
if [ "$OS" = macos ]; then
  cp "$HERE/mac/crucible-overlord-mcp" "$O/bin/"; chmod +x "$O/bin/crucible-overlord-mcp"
  for a in aarch64 x86_64; do
    mkdir -p "$t/$a"; curl -fsSL -o "$t/$a.tgz" "$URL/uv-$a-apple-darwin.tar.gz"
    tar -xzf "$t/$a.tgz" -C "$t/$a" --strip-components 1
  done
  lipo -create -output "$O/bin/uv" "$t/aarch64/uv" "$t/x86_64/uv"; chmod +x "$O/bin/uv"
  UVX="$O/bin/uv"
else
  cp "$HERE/windows/overlord.ps1" "$HERE/windows/claude_code.py" "$O/bin/"
  curl -fsSL -o "$t/uv.zip" "$URL/uv-x86_64-pc-windows-msvc.zip"
  (cd "$t" && python -c "import zipfile; zipfile.ZipFile('uv.zip').extractall('.')")
  cp "$t/uv.exe" "$O/bin/uv.exe"
  UVX="$O/bin/uv.exe"
fi
rm -rf "$t"
if [ -f "$REPO/overlord/uv.lock" ]; then cp "$REPO/overlord/uv.lock" "$O/"; else "$UVX" lock --project "$O"; fi
echo "Crucible Overlord $(sed -nE 's/^version = "([^"]+)"/\1/p' "$O/pyproject.toml" | head -1) staged ($("$UVX" --version))"
