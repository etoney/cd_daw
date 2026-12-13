"""Castle Danger Link client against a pretend hub + Mix System track plugins speaking the JUCE wire format."""
import json
import socket
import struct
import threading
import time

import pytest

from crucible_overlord.cdlink import MAGIC, CDLink, encode


class FakeHub:
    """Hub (like the first plugin to load) with three track plugins."""

    def __init__(self):
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen()
        self.port = self.srv.getsockname()[1]
        self.peers = {
            "svt1": {"kind": "servant", "name": "Bass", "params": {"input": 0.0, "t1g": 0.0, "toneOn": 1.0},
                     "extra": {"track": "EZbass1", "role": "Bass", "chain": "bass"}, "lock": False},
            "svt2": {"kind": "servant", "name": "Drums", "params": {"input": 0.0, "t1g": 0.0},
                     "extra": {"track": "EZdrummer", "role": "Drums", "chain": "drums"}, "lock": True},
            "vox1": {"kind": "servant", "name": "Vocals", "params": {"input": 0.0, "trim": 0.0},
                     "extra": {"track": "Lead Vox", "role": "Lead Vocal", "chain": "vocals"}, "lock": False},
        }
        self.received = []
        threading.Thread(target=self.serve, daemon=True).start()

    def frames(self, conn):
        buf = b""
        while True:
            chunk = conn.recv(65536)
            if not chunk:
                return
            buf += chunk
            while len(buf) >= 8:
                magic, size = struct.unpack("<II", buf[:8])
                assert magic == MAGIC
                if len(buf) < 8 + size:
                    break
                yield json.loads(buf[8:8 + size]); buf = buf[8 + size:]

    def status(self, conn, pid, to="*"):
        p = self.peers[pid]
        conn.sendall(encode({"type": "status", "from": pid, "kind": p["kind"], "to": to, "protocol": 1,
                             "name": p["name"], "version": "1.0", "params": p["params"], "extra": p["extra"]}))

    def serve(self):
        conn, _ = self.srv.accept()
        conn.sendall(encode({"type": "status", "from": "mst", "kind": "master", "to": "*", "protocol": 1, "name": "Mix Bus"}))
        for m in self.frames(conn):
            self.received.append(m)
            if m["type"] == "hello":
                for pid in self.peers:
                    self.status(conn, pid, m["from"])
            elif m["type"] == "set" and m["to"] in self.peers:
                p = self.peers[m["to"]]
                changed = []
                for k, v in m["params"].items():
                    if p["lock"] and k.startswith("t"):
                        continue
                    if k in p["params"]:
                        p["params"][k] = v; changed.append(k)
                conn.sendall(encode({"type": "applied", "from": m["to"], "kind": p["kind"], "to": m["from"], "protocol": 1,
                                     "params": p["params"], "changed": ",".join(changed)}))


@pytest.fixture
def link():
    hub = FakeHub()
    c = CDLink(port=hub.port)
    c.start()
    end = time.time() + 3
    while not c.connected and time.time() < end:
        time.sleep(0.05)
    c.refresh(0.3)
    yield c, hub
    c.stop()


def test_lists_plugins_with_tracks(link):
    c, hub = link
    kinds = sorted(p.kind for p in c.plugins())
    assert kinds == ["master", "servant", "servant", "servant"]
    bass = c.find("ezbass1")
    assert bass.summary()["role"] == "Bass" and bass.name == "Bass"
    assert c.find("vocals").extra["track"] == "Lead Vox"   # a track plugin by its own name
    # Overlord never announces itself as a plugin (Mix Bus would count it)
    assert all(m["type"] in ("hello", "set") and m["kind"] == "overlord" for m in hub.received)


def test_set_track_plugin_input(link):
    c, hub = link
    res = c.set_params("EZbass", {"input": 3.5})
    assert res["changed"] == ["input"] and res["now"]["input"] == 3.5
    assert hub.peers["svt1"]["params"]["input"] == 3.5


def test_what_a_plugin_keeps_is_reported(link):
    c, hub = link
    res = c.set_params("EZdrummer", {"input": 2.0, "t1g": -3.0})
    assert res["changed"] == ["input"] and res["ignored"] == ["t1g"] and "note" in res


def test_ambiguous_target(link):
    c, _ = link
    with pytest.raises(LookupError, match="several"):
        c.find("servant")


class FakeMasterHub(FakeHub):
    """Adds Mix Bus, which answers Overlord's query and commands."""

    def serve(self):
        conn, _ = self.srv.accept()
        stage = {"v": "prescribed"}
        conn.sendall(encode({"type": "status", "from": "mst", "kind": "master", "to": "*", "protocol": 1, "name": "Mix Bus"}))
        for m in self.frames(conn):
            self.received.append(m)
            if m["type"] == "hello":
                conn.sendall(encode({"type": "status", "from": "mst", "kind": "master", "to": m["from"], "protocol": 1, "name": "Mix Bus"}))
            elif m["type"] == "master-query" and m["to"] == "mst":
                conn.sendall(encode({"type": "master-report", "from": "mst", "kind": "master", "to": m["from"], "protocol": 1,
                                     "report": {"system": "Castle Danger Mix System", "stage": stage["v"], "next_step": "APPLY", "genres": [1], "heard": {"lufs": -10.3, "bands": [1, 2]}}}))
            elif m["type"] == "master-command" and m["to"] == "mst":
                ok = m["command"] == "apply"
                if ok:
                    stage["v"] = "applied"
                conn.sendall(encode({"type": "master-result", "from": "mst", "kind": "master", "to": m["from"], "protocol": 1,
                                     "command": m["command"], "ok": ok, **({} if ok else {"error": "REFINE comes after APPLY"}),
                                     "report": {"stage": stage["v"]}}))


def test_master_query_and_steps():
    hub = FakeMasterHub()
    c = CDLink(port=hub.port)
    c.start()
    end = time.time() + 3
    while not c.connected and time.time() < end:
        time.sleep(0.05)
    c.refresh(0.3)
    try:
        rep = c.master_report()
        assert rep["stage"] == "prescribed" and rep["next_step"] == "APPLY"
        res = c.master_command("refine")
        assert not res["ok"] and "after APPLY" in res["error"]
        res = c.master_command("apply")
        assert res["ok"] and res["report"]["stage"] == "applied"
        with pytest.raises(ValueError):
            c.master_command("summon")
    finally:
        c.stop()


class OldMasterHub(FakeMasterHub):
    """The old The Master: its report doesn't say it's the Mix System."""

    def serve(self):
        conn, _ = self.srv.accept()
        conn.sendall(encode({"type": "status", "from": "mst", "kind": "master", "to": "*", "protocol": 1, "name": "The Master"}))
        for m in self.frames(conn):
            if m["type"] == "hello":
                conn.sendall(encode({"type": "status", "from": "mst", "kind": "master", "to": m["from"], "protocol": 1, "name": "The Master"}))
            elif m["type"] == "master-query" and m["to"] == "mst":
                conn.sendall(encode({"type": "master-report", "from": "mst", "kind": "master", "to": m["from"], "protocol": 1,
                                     "report": {"stage": "applied"}}))


def test_the_old_master_is_turned_away():
    hub = OldMasterHub()
    c = CDLink(port=hub.port)
    c.start()
    end = time.time() + 3
    while not c.connected and time.time() < end:
        time.sleep(0.05)
    c.refresh(0.3)
    try:
        with pytest.raises(RuntimeError, match="Mix Bus"):
            c.master_report()
    finally:
        c.stop()
