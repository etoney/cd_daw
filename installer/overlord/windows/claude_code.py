"""Adds Crucible's Overlord to Claude Code's own list of MCP servers (user scope, in ~/.claude.json), or takes it out.

Claude Code keeps its state in the same file, so only mcpServers.crucible is touched: everything else is written back
as it was read, a copy of the file is kept the first time (.before-crucible), and the new file replaces the old one in
one step. A file that isn't valid JSON is left alone.

    python claude_code.py add <entry.json>
    python claude_code.py remove
"""
import json
import os
import shutil
import sys
import tempfile


def main(argv):
    mode = argv[1] if len(argv) > 1 else ""
    path = os.path.join(os.path.expanduser("~"), ".claude.json")
    cfg = {}
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            text = f.read()
        if text.strip():
            try:
                cfg = json.loads(text)
            except ValueError:
                print("SKIPPED: ~/.claude.json is not valid JSON, so it was left alone")
                return 0
        backup = path + ".before-crucible"
        if not os.path.exists(backup):
            shutil.copyfile(path, backup)
    elif mode == "remove":
        return 0
    if not isinstance(cfg, dict):
        print("SKIPPED: ~/.claude.json isn't a JSON object, so it was left alone")
        return 0
    servers = cfg.get("mcpServers")
    if not isinstance(servers, dict):
        servers = {}
    if mode == "add":
        with open(argv[2], encoding="utf-8-sig") as f:
            servers["crucible"] = json.load(f)
    elif mode == "remove":
        if "crucible" not in servers:
            return 0
        del servers["crucible"]
    else:
        print(__doc__)
        return 2
    cfg["mcpServers"] = servers
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(path), prefix=".claude.json.", suffix=".tmp")
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(cfg, f, indent=2, ensure_ascii=False)
        f.write("\n")
    os.replace(tmp, path)
    print(("Crucible added to" if mode == "add" else "Crucible removed from") + " Claude Code (" + path + ")")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
