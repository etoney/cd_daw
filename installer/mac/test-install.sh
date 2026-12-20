#!/usr/bin/env bash
# Installs the Crucible pkg on the CI Mac as a person would (a quarantined download), then checks the app,
# Crucible's Overlord (its setup and --check) and the Claude settings (its entry added, everything else kept).
set -euo pipefail
PKG="$1"
fail=0; err () { echo "::error::$*"; fail=1; }
# a Claude settings file that already has other servers (the Mix System's Overlord among them)
CFG="$HOME/Library/Application Support/Claude/claude_desktop_config.json"
mkdir -p "$(dirname "$CFG")"
cat > "$CFG" <<JSON
{ "mcpServers": {
    "other": { "command": "/bin/echo", "args": ["hi"] },
    "overlord": { "command": "/Library/Application Support/Castle Danger/Overlord/bin/overlord-mcp", "args": [] } },
  "keepMe": true }
JSON
echo "console user: $(stat -f%Su /dev/console)  me: $(id -un)"
xattr -w com.apple.quarantine "0081;00000000;Safari;" "$PKG"
sudo installer -pkg "$PKG" -target / -verboseR
A="/Applications/CDMC Crucible.app"
[ -x "$A/Contents/MacOS/CDMC Crucible" ] || err "CDMC Crucible.app isn't in /Applications"
codesign --verify --deep --strict "$A"
spctl --assess --type execute -vv "$A" || echo "::warning::Gatekeeper doesn't accept the app (not notarized?)"
echo "installed: $(defaults read "$A/Contents/Info" CFBundleShortVersionString)"
O="/Library/Application Support/Castle Danger/Crucible Overlord"
MCP="$O/bin/crucible-overlord-mcp"
if [ -d "$O" ]; then
  [ -x "$MCP" ] || err "crucible-overlord-mcp missing"
  echo "uv: $(lipo -archs "$O/bin/uv")"
  if [ "$(stat -f%Su /dev/console)" != "$(id -un)" ]; then
    echo "::warning::nobody is logged in at this runner's screen, so the per-user setup was skipped; running it as this user"
    "$MCP" --setup || err "Overlord setup failed"
    /usr/bin/osascript -l JavaScript installer/overlord/mac/connect-claude.js "$MCP"
  fi
  "$MCP" --check || err "Crucible's Overlord isn't ready after the install"
  python3 - "$CFG" "$MCP" <<'PY' || fail=1
import json, sys
cfg = json.load(open(sys.argv[1])); s = cfg["mcpServers"]
assert s["crucible"] == {"command": sys.argv[2], "args": []}, s.get("crucible")
assert s["other"]["args"] == ["hi"] and "overlord" in s and cfg["keepMe"] is True, cfg
print("Claude settings: ok")
PY
  [ -f "$CFG.before-crucible" ] || err "no copy of the Claude settings was kept"
  python3 - "$HOME/.claude.json" "$MCP" <<'PY' || fail=1
import json, sys
s = json.load(open(sys.argv[1]))["mcpServers"]
assert s["crucible"] == {"type": "stdio", "command": sys.argv[2], "args": []}, s.get("crucible")
print("Claude Code settings: ok")
PY
  # it answers Claude: an MCP initialize over stdio, then the list of tools
  python3 - "$MCP" <<'PY' || fail=1
import json, subprocess, sys
p = subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
def send(m): p.stdin.write(json.dumps(m) + "\n"); p.stdin.flush()
send({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "ci", "version": "1"}}})
init = json.loads(p.stdout.readline())
send({"jsonrpc": "2.0", "method": "notifications/initialized"})
send({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
tools = [t["name"] for t in json.loads(p.stdout.readline())["result"]["tools"]]
p.terminate()
assert init["result"]["serverInfo"]["name"] == "crucible", init
assert "daw_stage" in tools and "daw_session" in tools, tools
print(f"Overlord answers: {len(tools)} tools")
PY
  tail -30 "/Library/Logs/CDMC Crucible.log" || true
fi
exit $fail
