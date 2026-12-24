"""Signs the commands Overlord sends to CDMC Crucible (app/LinkLock.h checks them).

The link is a shared line on this computer: every Castle Danger plugin hears every message, and any program can connect.
So a command counts only when it carries an HMAC-SHA256 made with a key that Crucible keeps in the user's own folder.
The key itself is never sent.
"""
from __future__ import annotations

import hashlib
import hmac
import json
import os
import sys
import time
from pathlib import Path

SIGNED_SINCE = (1, 0, 9)   # Crucible versions before this take plain commands


def key_file() -> Path:
    if sys.platform == "darwin":
        base = Path.home() / "Library" / "Application Support"
    elif os.name == "nt":
        base = Path(os.environ.get("APPDATA") or Path.home() / "AppData" / "Roaming")
    else:
        base = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
    return base / "Castle Danger" / "Crucible" / "link.key"


def key_files() -> list[Path]:
    """Where to look, in order. On Windows also under the home folder, in case APPDATA points somewhere else for the
    program that started Overlord."""
    out = [key_file()]
    if os.name == "nt":
        alt = Path.home() / "AppData" / "Roaming" / "Castle Danger" / "Crucible" / "link.key"
        if alt not in out:
            out.append(alt)
    return out


def wants_signed(version: str) -> bool:
    """Whether this Crucible checks signatures. An unreadable version counts as new."""
    try:
        parts = tuple(int(p) for p in version.split(".")[:3])
    except ValueError:
        return True
    return parts >= SIGNED_SINCE


def sign(key: str, body: str) -> str:
    return hmac.new(key.encode("ascii"), body.encode("utf-8"), hashlib.sha256).hexdigest()


def signed(request: str, command: str, args: dict, key: str | None = None) -> dict:
    """The message to send for one command."""
    if key is None:
        why = ""
        for path in key_files():
            try:
                key = path.read_text(encoding="ascii").strip()
                break
            except OSError as exc:
                why = why or f"{path}: {exc.strerror}"
        if key is None:
            raise RuntimeError(f"Crucible's link key couldn't be read ({why}). Open Crucible, then try again.")
    body = json.dumps({"request": request, "time": int(time.time() * 1000), "command": command, "args": args}, separators=(",", ":"))
    return {"type": "daw-command", "request": request, "body": body, "sig": sign(key, body)}
