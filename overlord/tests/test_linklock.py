"""The lock on Crucible's link: what Overlord signs (Crucible's side is checked by DawTests and test_daw_e2e)."""
import json

import pytest

from crucible_overlord import linklock

KEY = "ab" * 32


def test_signature_is_plain_hmac_sha256():
    assert linklock.sign("key", "The quick brown fox jumps over the lazy dog") == "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8"


def test_a_signed_command_never_carries_the_key():
    m = linklock.signed("r1", "set-track", {"track": "Köln \u201cLead\u201d", "volume_db": -3}, key=KEY)
    body = json.loads(m["body"])
    assert body["request"] == m["request"] == "r1" and body["command"] == "set-track" and body["args"]["track"] == "Köln \u201cLead\u201d"
    assert m["sig"] == linklock.sign(KEY, m["body"]) and "command" not in m
    assert KEY not in json.dumps(m)


def test_older_crucibles_get_plain_commands():
    assert not linklock.wants_signed("1.0.8") and linklock.wants_signed("1.0.9") and linklock.wants_signed("1.1.0") and linklock.wants_signed("?")


def test_no_key_says_what_to_do(tmp_path, monkeypatch):
    monkeypatch.setattr(linklock, "key_file", lambda: tmp_path / "none.key")
    with pytest.raises(RuntimeError, match="Open Crucible"):
        linklock.signed("r1", "session", {})
