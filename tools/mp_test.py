#!/usr/bin/env python3
"""Multiplayer end-to-end test driver for RepGame.

Spins up a real RepGameServer plus headless RepGame clients, drives them via
the REPGAME_MP_CTL command file, and asserts on the REPGAME_MP_DUMP JSONL
stream (see docs/entities.md "Multiplayer entity sync", the mp-test skill
and src/common/mp_test.cpp).

Usage: tools/mp_test.py [-k substr] [--list] [--keep]
"""

import argparse
import json
import math
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

from rep_dbg import gc as rep_dbg_gc

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SERVER = os.path.join(ROOT, "out/server/RepGameServer")
CLIENT = os.path.join(ROOT, "out/linux/release/RepGame")

# Chunks are 62x62; the entity view window is +-8 chunks so two clients a
# chunk or three apart both see an entity dropped between them.
POS_A = (10.0, 90.0, 10.0)
POS_B = (260.0, 90.0, 10.0)  # chunk 4: A keeps chunk-0 ownership past the +2 hysteresis
POS_C = (150.0, 90.0, 10.0)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Dump:
    """Tail of a client's JSONL dump file."""

    def __init__(self, path):
        self.path = path
        self.events = []
        self.states = []
        self._off = 0

    def poll(self):
        try:
            with open(self.path, "r") as f:
                f.seek(self._off)
                data = f.read()
                self._off = f.tell()
        except OSError:
            return
        for line in data.splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                obj = json.loads(line)
            except json.JSONDecodeError:
                continue
            if obj.get("type") == "event":
                self.events.append(obj)
            elif obj.get("type") == "state":
                self.states.append(obj)

    def last_state(self):
        return self.states[-1] if self.states else None

    def has_event(self, name):
        return any(e.get("name") == name for e in self.events)

    def find_event(self, name):
        for e in self.events:
            if e.get("name") == name:
                return e
        return None


class Client:
    def __init__(self, run, name, pos, fly=True):
        self.run = run
        self.name = name
        self.fly = fly
        self.dir = os.path.join(run.dir, "client_" + name)
        os.makedirs(self.dir)
        self.ctl_path = os.path.join(self.dir, "ctl.txt")
        self.dump = Dump(os.path.join(self.dir, "dump.jsonl"))
        self.log_path = os.path.join(self.dir, "stderr.log")
        open(self.ctl_path, "w").close()
        self.pos = pos
        self.proc = None

    def start(self):
        env = dict(os.environ)
        env.update({
            "HOME": self.dir,
            "SDL_VIDEODRIVER": "offscreen",
            "SDL_AUDIODRIVER": "dummy",
            "REPGAME_PORT": str(self.run.port),
            "REPGAME_MP_CTL": self.ctl_path,
            "REPGAME_MP_DUMP": self.dump.path,
            "REPGAME_MP_DUMP_EVERY": "6",
            "REPGAME_RENDER_DISTANCE": "6",
            # Crash backtraces land in the client's captured log on failure.
            "REPGAME_CRASH_BACKTRACE": "1",
        })
        if self.fly:
            # speed 0 pins the camera; goto commands move the pin.
            env["REPGAME_FLY"] = "%s,%s,%s,0,0,0" % self.pos
        self.log = open(self.log_path, "w")
        self.proc = subprocess.Popen(
            [CLIENT, "World1", "localhost"],
            cwd=self.dir, env=env, stdout=self.log, stderr=subprocess.STDOUT)

    def cmd(self, line):
        with open(self.ctl_path, "a") as f:
            f.write(line + "\n")

    def goto(self, x, y, z):
        self.pos = (x, y, z)
        self.cmd("goto %s %s %s" % (x, y, z))

    def quit(self):
        self.cmd("quit")

    def stop(self):
        if self.proc is None:
            return
        try:
            self.proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        try:
            self.log.close()
        except Exception:
            pass

    def log_tail(self, n=30):
        try:
            with open(self.log_path) as f:
                return "".join(f.readlines()[-n:])
        except OSError:
            return "<no log>"


class Run:
    def __init__(self, name, keep=False):
        self.name = name
        scratch = rep_dbg_gc.mptest_scratch()
        os.makedirs(scratch, exist_ok=True)
        self.dir = tempfile.mkdtemp(prefix="mptest_%s_" % name, dir=scratch)
        with open(os.path.join(self.dir, rep_dbg_gc.MPTEST_ACTIVE), "w") as f:
            f.write(str(os.getpid()))
        self.keep = keep
        self.port = free_port()
        self.server = None
        self.server_log_path = os.path.join(self.dir, "server.log")
        self.clients = {}

    def start_server(self):
        sdir = os.path.join(self.dir, "server_home")
        os.makedirs(sdir, exist_ok=True)
        env = dict(os.environ)
        env["HOME"] = sdir
        self.server_log = open(self.server_log_path, "a")
        self.server = subprocess.Popen(
            ["stdbuf", "-oL", "-eL", SERVER, str(self.port)], cwd=sdir, env=env,
            stdout=self.server_log, stderr=subprocess.STDOUT)

    def restart_server(self):
        rc0 = self.server.poll()
        self.server.send_signal(signal.SIGINT)
        try:
            self.server.wait(timeout=15)
        except subprocess.TimeoutExpired:
            self.server.kill()
            self.server.wait(timeout=15)
            print("server did not exit on SIGINT within 15s (pre-kill rc=%s)" % rc0)
        print("server exited rc=%s (pre-signal poll=%s)" % (self.server.returncode, rc0))
        self.start_server()
        time.sleep(1.0)

    def client(self, name, pos, fly=True):
        c = Client(self, name, pos, fly=fly)
        self.clients[name] = c
        c.start()
        return c

    def cmd_all(self, line):
        for c in self.clients.values():
            c.cmd(line)

    def wait_ready(self, *clients, timeout=120):
        deadline = time.time() + timeout
        pending = {c.name: c for c in clients}
        while pending and time.time() < deadline:
            for c in list(pending.values()):
                c.dump.poll()
                if c.dump.has_event("ready"):
                    del pending[c.name]
                elif c.proc.poll() is not None:
                    raise Fail("client %s exited early\n%s" % (c.name, c.log_tail()))
            if pending:
                time.sleep(0.1)
        if pending:
            raise Fail("clients never became ready: %s" % ",".join(pending))

    def wait(self, desc, pred, timeout=60, period=0.05):
        deadline = time.time() + timeout
        while time.time() < deadline:
            for c in self.clients.values():
                c.dump.poll()
            if pred():
                return True
            time.sleep(period)
        raise Fail("timeout waiting for: %s" % desc)

    def sleep_ticks(self, n, tick_hz=144):
        end = time.time() + n / tick_hz
        while time.time() < end:
            for c in self.clients.values():
                c.dump.poll()
            time.sleep(0.02)

    def teardown(self, failed):
        for c in self.clients.values():
            try:
                c.quit()
            except Exception:
                pass
        time.sleep(1.0)
        for c in self.clients.values():
            c.stop()
        if self.server:
            try:
                self.server.send_signal(signal.SIGINT)
                self.server.wait(timeout=15)
            except Exception:
                self.server.kill()
            try:
                self.server_log.close()
            except Exception:
                pass
        try:
            os.unlink(os.path.join(self.dir, rep_dbg_gc.MPTEST_ACTIVE))
        except OSError:
            pass
        if failed or self.keep:
            print("  artifacts kept: %s" % self.dir)
        else:
            shutil.rmtree(self.dir, ignore_errors=True)

    def server_log_tail(self, n=30):
        try:
            with open(self.server_log_path) as f:
                return "".join(f.readlines()[-n:])
        except OSError:
            return "<no server log>"


class Fail(Exception):
    pass


def items_of(st):
    return st.get("items", []) if st else []


def mobs_of(st):
    # Remote-player avatars (uid != 0) are synced via player packets, not the
    # entity protocol — they legitimately have no net_id.
    return [m for m in (st.get("mobs", []) if st else []) if m.get("uid", 0) == 0]


def bodies_of(st):
    return st.get("bodies", []) if st else []


def arrows_of(st):
    return st.get("arrows", []) if st else []


def carts_of(st):
    return st.get("vehicles", []) if st else []


def find_cart(st, net_id=None):
    for c in carts_of(st):
        if net_id is None or c["net_id"] == net_id:
            return c
    return None


def find_arrow(st, net_id=None):
    for a in arrows_of(st):
        if net_id is None or a["net_id"] == net_id:
            return a
    return None


def find_item(st, net_id=None):
    for it in items_of(st):
        if net_id is None or it["net_id"] == net_id:
            return it
    return None


def find_mob(st, net_id=None, type_name=None):
    for m in mobs_of(st):
        if net_id is not None and m["net_id"] != net_id:
            continue
        if type_name is not None and m["type_name"] != type_name:
            continue
        return m
    return None


def inv_count(st, name):
    return (st.get("inventory", {}) or {}).get(name, 0) if st else 0


def item_count(st, name):
    return sum(i.get("count", 0) for i in items_of(st) if i.get("item_name") == name)


def loot_count(st, name):
    # Inventory stacks plus ground drops: break loot spawns as item
    # entities, then gets collected — the total rides out the pickup race.
    return inv_count(st, name) + item_count(st, name)


def dist(a, b):
    return sum((x - y) ** 2 for x, y in zip(a, b)) ** 0.5


def cprobe(c, kind, x, y, z, timeout=8):
    """Issue one cprobe and poll for the matching event; returns the newest
    detail for this kind+pos, or None on timeout."""
    base = len(c.dump.events)
    c.cmd("cprobe %s %d %d %d" % (kind, x, y, z))
    end = time.time() + timeout
    while time.time() < end:
        c.dump.poll()
        hits = [e for e in c.dump.events[base:]
                if e.get("name") == "cprobe"
                and e.get("detail", {}).get("kind") == kind
                and e.get("detail", {}).get("pos") == [x, y, z]]
        if hits:
            return hits[-1]["detail"]
        time.sleep(0.05)
    return None


def cslot(detail, slot):
    """The {"slot","name","count"} entry for `slot` in a cprobe detail."""
    for s in (detail or {}).get("slots", []):
        if s["slot"] == slot:
            return s
    return None


def wait_cslot(run, c, kind, pos, slot, name=None, count=None, timeout=40, desc=None):
    """Re-probe until the container's `slot` holds `name` x `count`
    (name=None means empty). Returns the satisfying cprobe detail."""
    deadline = time.time() + timeout
    detail = None
    while time.time() < deadline:
        detail = cprobe(c, kind, *pos, timeout=8)
        if detail is not None:
            s = cslot(detail, slot)
            if name is None and s is None:
                return detail
            if s is not None and s["name"] == name and (count is None or s["count"] == count):
                return detail
        time.sleep(0.4)
    raise Fail("timeout waiting for %s %s slot %d = %s x%s (last=%s)"
               % (desc or "container", kind, slot, name, count, detail))


def signprobe(c, x, y, z, timeout=8):
    """Issue one signprobe and poll for the matching event; returns the
    newest detail for this pos, or None on timeout."""
    base = len(c.dump.events)
    c.cmd("signprobe %d %d %d" % (x, y, z))
    end = time.time() + timeout
    while time.time() < end:
        c.dump.poll()
        hits = [e for e in c.dump.events[base:]
                if e.get("name") == "signprobe"
                and e.get("detail", {}).get("pos") == [x, y, z]]
        if hits:
            return hits[-1]["detail"]
        time.sleep(0.05)
    return None


def wait_sign(run, c, pos, lines, timeout=40, desc=None):
    """Re-probe until the sign's stored lines equal `lines` ('|'-joined;
    "" means no record or an all-empty one). Returns the detail."""
    # signprobe always joins all four lines, so pad expected with empties.
    want = "|".join((lines.split("|") + ["", "", "", ""])[:4]) if lines else ""
    deadline = time.time() + timeout
    detail = None
    while time.time() < deadline:
        detail = signprobe(c, *pos, timeout=8)
        if detail is not None:
            got = detail.get("lines", "") if detail.get("has", 0) else ""
            if got.rstrip("|") == want.rstrip("|"):
                return detail
        time.sleep(0.4)
    raise Fail("timeout waiting for sign %s lines = %r (last=%s)"
               % (desc or "", lines, detail))


def wait_block(run, c, x, y, z, name, timeout=60):
    """Re-probe until the block at pos reports `name`."""
    deadline = time.time() + timeout
    got = None
    while time.time() < deadline:
        got = wait_probe(run, c, x, y, z, timeout=10).get("name")
        if got == name:
            return
    raise Fail("timeout waiting for block %s at %d %d %d (got %s)" % (name, x, y, z, got))


def wait_probe(run, c, x, y, z, timeout=30):
    """Probe until the block event arrives AND its chunk is loaded; returns
    the last event detail."""
    deadline = time.time() + timeout
    n0 = len(c.dump.events)
    detail = None
    while time.time() < deadline:
        c.cmd("probe %d %d %d" % (x, y, z))
        base = len(c.dump.events)
        t1 = time.time() + 10
        while time.time() < t1:
            c.dump.poll()
            hit = [e for e in c.dump.events[base:]
                   if e.get("name") == "probe" and e.get("detail", {}).get("pos") == [x, y, z]]
            if hit:
                detail = hit[-1]["detail"]
                break
            time.sleep(0.1)
        if detail is None:
            # Fall back to any probe event for this pos (older commands).
            for e in c.dump.events[n0:]:
                if e.get("name") == "probe" and e.get("detail", {}).get("pos") == [x, y, z]:
                    detail = e["detail"]
        if detail is not None and detail.get("name") != "unloaded":
            return detail
        time.sleep(0.5)
    if detail is None:
        raise Fail("probe %d %d %d never returned" % (x, y, z))
    return detail


def _is_solid(ev):
    return ev is not None and ev.get("name") not in ("AIR", "unloaded") and ev.get("block", 0) != 0


def find_ground_y(run, c, x, z, y_hi=120, y_lo=-30):
    """Probe a column for the topmost non-air block; returns its top y.

    Two-phase: coarse steps of 4, then a fine scan of the hit band."""
    hit = None
    for y in range(y_hi, y_lo, -4):
        if _is_solid(wait_probe(run, c, x, y, z)):
            hit = y
            break
    if hit is None:
        raise Fail("no ground found at %d,%d" % (x, z))
    for y in range(min(hit + 4, y_hi), hit, -1):
        if _is_solid(wait_probe(run, c, x, y, z)):
            return y + 1
    return hit + 1


def goto_ground(run, c, x, z, eye=2.0):
    gy = find_ground_y(run, c, int(x), int(z))
    c.goto(x, gy + eye, z)
    return gy


PLATFORM_Y = 100  # block layer; top surface at PLATFORM_Y + 1


def platform(run, who, cx, cz):
    """Build a deterministic 5x5 stone pad so scenarios don't depend on the
    heightmap (canopy leaves / unloaded probes made find_ground_y racy).
    Returns the y of the pad's top surface."""
    for dx in range(-2, 3):
        for dz in range(-2, 3):
            who.cmd("setblock %d %d %d STONE" % (cx + dx, PLATFORM_Y, cz + dz))
    return PLATFORM_Y + 1


def _fill_sliced(run, c, lo, hi, block, slab_cells=2048):
    """One ctl `fill` per y-slab of <= slab_cells, spread a few ticks apart:
    a single ~16k-cell fill queues every PlayerBlockPlacedEvent (plus the
    neighbour wakes each one schedules) into ONE update drain and trips its
    100k-event abort."""
    dx = hi[0] - lo[0] + 1
    dz = hi[2] - lo[2] + 1
    slab_h = max(1, slab_cells // (dx * dz))
    y0 = lo[1]
    first = True
    while y0 <= hi[1]:
        y1 = min(y0 + slab_h - 1, hi[1])
        if not first:
            run.sleep_ticks(3)
        first = False
        c.cmd("fill %d %d %d %d %d %d %s" % (lo[0], y0, lo[2], hi[0], y1, hi[2], block))
        y0 = y1 + 1


def _nether_spawn_arena(run, c, x, y, z):
    """Sealed netherrack arena 24-44 blocks east of a hovering player at
    (x,y,z): a plain pad is lit by the lava lake it sits on (lava emits 15)
    and lava flows into any cleared air, so the arena walls/ceiling the box.
    The scan starts at py+16 — inside the air — so the first collider is the
    floor, headroom is air, no lava light gets in, sky is 0 in the nether."""
    px, py, pz = int(x), int(y), int(z)
    pad_y = py - 4
    _fill_sliced(run, c, (px + 21, pad_y, pz - 7), (px + 47, py + 18, pz + 7), "NETHERRACK")
    run.sleep_ticks(6)
    _fill_sliced(run, c, (px + 22, pad_y + 1, pz - 6), (px + 46, py + 17, pz + 6), "AIR")


def settle(run, A, B):
    """Deterministic arenas: a stone pad under each client, cameras pinned
    just above them so chunk ownership is decided horizontally. Returns the
    pad-top y (same for both)."""
    gy = platform(run, A, 10, 10)
    platform(run, B, 260, 10)
    A.goto(10.5, gy + 1.7, 10.5)
    B.goto(260.5, gy + 1.7, 10.5)
    # Role grants apply only once the local chunk is CHUNK_LIVE. Now that the
    # first VIEW is already the pinned position (no bogus origin advertisement
    # warming the shared band first), the far edge of each client's torus —
    # exactly where the other player stands — loads last. Wait until every
    # advertised chunk's grant has landed on both clients: rx=rd=6, ry=3.
    full = (2 * 6 + 1) * (2 * 3 + 1) * (2 * 6 + 1)
    run.wait("full role coverage", lambda: all(
        c.dump.last_state() is not None and
        sum(c.dump.last_state()["roles"].values()) >= full
        for c in (A, B)), timeout=300)
    run.sleep_ticks(80)
    return gy


# --------------------------------------------------------------------------
# Scenarios. Each takes (run, clients...) and raises Fail on a bad assertion.
# --------------------------------------------------------------------------

def sc_item_mirror_visuals(run, A, B):
    """The reported bug: only the owner saw the item spin/bob."""
    gy = settle(run, A, B)
    A.cmd("drop DIRT 4 10.5 %d 10.5" % gy)
    A.goto(10.5, gy + 1.7, 16.5)  # out of pickup range, still chunk 0
    run.wait("item visible on B", lambda: find_item(B.dump.last_state()) is not None, timeout=60)
    run.sleep_ticks(30)
    st_a, st_b = A.dump.last_state(), B.dump.last_state()
    ia, ib = find_item(st_a), find_item(st_b)
    if not ia or not ib:
        raise Fail("item missing on a client")
    if ia["net_id"] != ib["net_id"]:
        raise Fail("net_id mismatch %s vs %s" % (ia["net_id"], ib["net_id"]))
    if ib["remote"] != 1 or ia["remote"] != 0:
        raise Fail("role flags wrong: A.remote=%s B.remote=%s" % (ia["remote"], ib["remote"]))
    run.wait("positions converge", lambda: (
        find_item(A.dump.last_state()) and find_item(B.dump.last_state()) and
        dist(find_item(A.dump.last_state())["pos"], find_item(B.dump.last_state())["pos"]) < 0.05),
        timeout=60)
    ib0 = find_item(B.dump.last_state())
    age0, yaw0, bob0 = ib0["age"], ib0["yaw"], ib0["bob"]
    run.sleep_ticks(20)
    ib1 = find_item(B.dump.last_state())
    if ib1["age"] <= age0:
        raise Fail("mirror age stuck: %d -> %d" % (age0, ib1["age"]))
    if not ib1["grounded"]:
        raise Fail("mirror not grounded at rest")
    if abs(ib1["yaw"] - yaw0) < 1e-3:
        raise Fail("mirror yaw frozen (the reported bug)")
    ia1 = find_item(A.dump.last_state())
    # Spin phase identical (same net-seeded spin_seed), yaw within age-skew
    # tolerance; bob amplitude equal within a small band.
    if abs(ib1["spin_seed"] - ia1["spin_seed"]) > 1e-4:
        raise Fail("spin_seed mismatch %f vs %f" % (ib1["spin_seed"], ia1["spin_seed"]))
    if abs(ib1["yaw"] - ia1["yaw"]) > 0.6:
        raise Fail("yaw divergence %f vs %f" % (ib1["yaw"], ia1["yaw"]))
    if abs(ib1["bob"] - ia1["bob"]) > 0.06:
        raise Fail("bob divergence %f vs %f" % (ib1["bob"], ia1["bob"]))


def sc_item_pickup(run, A, B):
    gy = settle(run, A, B)
    A.cmd("drop DIRT 5 10.5 %d 10.5" % gy)
    A.goto(10.5, gy + 1.7, 18.5)  # out of pickup range; B does the pickup
    run.wait("item on B", lambda: find_item(B.dump.last_state()) is not None, timeout=60)
    run.sleep_ticks(30)  # settle + pickup_delay (10 ticks on drop)
    B.goto(10.5, gy + 1.8, 10.5)
    run.wait("B picked it up", lambda: find_item(B.dump.last_state()) is None and
             find_item(A.dump.last_state()) is None, timeout=60)
    # ENTITY_REMOVE lands before PICKUP_RESULT — wait for the grant itself.
    run.wait("pickup_result on B", lambda: B.dump.has_event("pickup_result"), timeout=30)
    run.wait("grant applied", lambda: inv_count(B.dump.last_state(), "DIRT") == 5, timeout=30)
    st_b = B.dump.last_state()
    if inv_count(st_b, "DIRT") != 5:
        raise Fail("B inventory has %d DIRT, want 5" % inv_count(st_b, "DIRT"))
    if inv_count(A.dump.last_state(), "DIRT") != 0:
        raise Fail("A inventory changed")


def sc_pickup_race(run, A, B):
    gy = settle(run, A, B)
    A.cmd("drop STONE 7 10.5 %d 10.5" % gy)
    run.wait("item on B", lambda: find_item(B.dump.last_state()) is not None, timeout=60)
    run.sleep_ticks(30)
    # Both clients jump on it within the same tick window.
    A.goto(10.5, gy + 1.8, 10.5)
    B.goto(10.5, gy + 1.8, 10.5)
    run.wait("item gone both", lambda: find_item(A.dump.last_state()) is None and
             find_item(B.dump.last_state()) is None, timeout=90)
    run.wait("grant applied", lambda: inv_count(A.dump.last_state(), "STONE") +
             inv_count(B.dump.last_state(), "STONE") == 7, timeout=30)
    got = inv_count(A.dump.last_state(), "STONE") + inv_count(B.dump.last_state(), "STONE")
    if got != 7:
        raise Fail("total granted %d, want exactly 7 (dup or loss)" % got)


def role_of(run, c, x, y, z, timeout=30):
    """Issue `role` and wait for the matching event; returns the role int."""
    deadline = time.time() + timeout
    base = len(c.dump.events)
    while time.time() < deadline:
        c.cmd("role %d %d %d" % (x, y, z))
        t1 = time.time() + 5
        while time.time() < t1:
            c.dump.poll()
            hit = [e for e in c.dump.events[base:]
                   if e.get("name") == "role" and e.get("detail", {}).get("chunk") == [x, y, z]]
            if hit:
                return hit[-1]["detail"]["role"]
            time.sleep(0.1)
    raise Fail("role probe %d %d %d never returned" % (x, y, z))


def sc_first_view_correct(run, A, B):
    """Regression: the first advertised VIEW must be the real player chunk,
    not the pre-spawn default camera at (0,0,0)."""
    chunk_of = lambda p: [int(math.floor(v / 62)) for v in p]

    def first_view(c):
        for e in c.dump.events:
            if e.get("name") == "view_sent":
                return e
        return None

    # (a) Fly clients: the first VIEW is already the pin's chunk.
    run.wait("view_sent on A", lambda: first_view(A) is not None, timeout=60)
    run.wait("view_sent on B", lambda: first_view(B) is not None, timeout=60)
    for c, pos in ((A, POS_A), (B, POS_B)):
        center = first_view(c)["detail"]["center"]
        want = chunk_of(pos)
        if center != want:
            raise Fail("%s first VIEW center %s, want pin chunk %s" % (c.name, center, want))

    # (b) Non-fly client on a fresh HOME (spawn_pending path): the first VIEW
    # must come after the spawn column resolves — its center equals the chunk
    # of the camera pos in the state at/after that tick.
    C = run.client("C", POS_A, fly=False)
    run.wait("view_sent on C", lambda: first_view(C) is not None, timeout=180)
    ev = first_view(C)
    st = None
    deadline = time.time() + 30
    while st is None and time.time() < deadline:
        C.dump.poll()
        st = next((s for s in C.dump.states if s["tick"] >= ev["tick"]), None)
        if st is None:
            time.sleep(0.1)
    if st is None:
        raise Fail("no state dump at/after C's first VIEW (tick %d)" % ev["tick"])
    center = ev["detail"]["center"]
    cam_chunk = chunk_of(st["pos"])
    if center != cam_chunk:
        raise Fail("C first VIEW center %s != camera chunk %s (pos %s)" % (center, cam_chunk, st["pos"]))


def sc_boundary_rest(run, A, B):
    """Regression for the net_chunk/hysteresis desync: an item resting inside
    the 0.5-block margin of a foreign chunk must keep streaming (server keeps
    it in the old chunk), not freeze as a mirror."""
    gy = settle(run, A, B)
    # The +2-chunk incumbent hysteresis means no adjacent pair has a
    # deterministic A|B split — probe the actual roles and find the boundary:
    # a chunk A owns whose +x neighbour is owned by B.
    roles = {cx: (role_of(run, A, cx, 1, 0), role_of(run, B, cx, 1, 0)) for cx in range(-1, 7)}
    bc = None
    for cx in range(-1, 6):
        if roles[cx][0] == 2 and roles[cx + 1][0] != 2 and roles[cx + 1][1] == 2:
            bc = cx
    if bc is None:
        raise Fail("no A-owned|B-owned chunk boundary found, roles=%s" % (roles,))
    bx = 62 * (bc + 1)  # boundary x between chunk bc (A) and bc+1 (B)
    # Runway across the boundary.
    for dx in range(int(bx) - 4, int(bx) + 10):
        A.cmd("setblock %d %d 10 STONE" % (dx, gy - 1))
    run.sleep_ticks(10)
    # Phase 1: slide to rest inside the B-owned chunk's margin
    # (x in (bx, bx+0.5)). Pre-fix the sim would adopt floor(pos) as
    # net_chunk, see it as foreign, and stop streaming -> frozen mirror.
    A.cmd("drop DIRT 1 %f %d 10.5 0.15 0 0" % (bx - 0.3, gy))
    run.wait("item on both", lambda: find_item(A.dump.last_state()) is not None and
             find_item(B.dump.last_state()) is not None, timeout=60)
    nid = find_item(A.dump.last_state())["net_id"]

    def at_rest(c):
        i = find_item(c.dump.last_state(), nid)
        return i is not None and sum(abs(v) for v in i["vel"]) < 1e-3
    run.wait("item at rest on A", lambda: at_rest(A), timeout=120)
    run.wait("mirror at rest on B", lambda: at_rest(B), timeout=30)
    pa = find_item(A.dump.last_state(), nid)["pos"]
    pb = find_item(B.dump.last_state(), nid)["pos"]
    if not (bx < pa[0] < bx + 0.5):
        raise Fail("rest pos %s not in the boundary margin (%d,%d)" % (pa, bx, bx + 0.5))
    ia, ib = find_item(A.dump.last_state(), nid), find_item(B.dump.last_state(), nid)
    if ia["remote"] != 0 or ib["remote"] != 1:
        raise Fail("margin rest flipped roles: A.remote=%s B.remote=%s" % (ia["remote"], ib["remote"]))
    if dist(pa, pb) > 0.05:
        raise Fail("mirror frozen/diverged at margin rest: %s vs %s" % (pa, pb))
    # Phase 2: blast it deep into the B-owned chunk -> ownership transfers.
    A.cmd("tnt %f %d 10.5" % (bx - 1.5, gy + 1))
    run.wait("B owns / A mirrors", lambda: (
        find_item(B.dump.last_state(), nid) is not None and
        find_item(B.dump.last_state(), nid)["remote"] == 0 and
        find_item(A.dump.last_state(), nid) is not None and
        find_item(A.dump.last_state(), nid)["remote"] == 1), timeout=240)
    run.wait("positions converge", lambda: dist(
        find_item(A.dump.last_state(), nid)["pos"],
        find_item(B.dump.last_state(), nid)["pos"]) < 0.5, timeout=60)
    # The transfer wait above already proves the item sat >=0.5 deep inside
    # B's chunk; where it settles afterwards (it can slide back inside the
    # margin once the crater forms) doesn't matter — hysteresis keeps it B's.
    if find_item(A.dump.last_state(), nid)["pos"][0] <= bx:
        raise Fail("item slid back out of the B-owned chunk")


def sc_item_transfer(run, A, B):
    gy = settle(run, A, B)
    A.cmd("drop STONE 1 10.5 %d 10.5" % gy)
    A.goto(10.5, gy + 1.7, 16.5)
    run.wait("item exists", lambda: find_item(A.dump.last_state()) is not None, timeout=30)
    nid = find_item(A.dump.last_state())["net_id"]
    run.sleep_ticks(40)
    # Ownership = nearest player with +2 hysteresis: B moves onto the item's
    # chunk (tie, A keeps it), then A moves 4 chunks away so B wins outright.
    B.goto(10.5, gy + 1.7, 14.5)  # same chunk, outside the 2-block magnet
    run.sleep_ticks(60)
    A.goto(260.5, gy + 1.7, 10.5)
    # Player-driven ownership flips arrive as CHUNK_ROLE records (not
    # ENTITY_TRANSFER — that message is only for entity-driven crossings).
    run.wait("B owns / A mirrors", lambda: (
        find_item(B.dump.last_state(), nid) is not None and
        find_item(B.dump.last_state(), nid)["remote"] == 0 and
        find_item(A.dump.last_state(), nid) is not None and
        find_item(A.dump.last_state(), nid)["remote"] == 1), timeout=60)
    pa, pb = find_item(A.dump.last_state(), nid)["pos"], find_item(B.dump.last_state(), nid)["pos"]
    if dist(pa, pb) > 0.5:
        raise Fail("positions diverged after transfer: %s vs %s" % (pa, pb))


def sc_ownership_flip_no_dup(run, A, B):
    gy = settle(run, A, B)
    # Test entities live at mid-pad (chunk 2): both pads' views always cover
    # it, and it sits out of either pad's item pickup range.
    A.cmd("drop DIRT 1 135.5 %d 10.5" % gy)
    A.cmd("drop STONE 2 136.5 %d 10.5" % gy)
    A.cmd("mob PIG 135.5 %d 12.5" % gy)
    pre = {m["net_id"] for m in mobs_of(B.dump.last_state())}
    run.wait("entities on B", lambda: len(items_of(B.dump.last_state())) >= 2 and
             any(m["net_id"] not in pre for m in mobs_of(B.dump.last_state())), timeout=60)
    # Ids of the entities this scenario spawned (near x=135).
    def test_ids(c):
        st = c.dump.last_state()
        near = lambda p: 130 <= p[0] < 142
        return {e["net_id"] for e in items_of(st) + mobs_of(st) if near(e["pos"])}
    run.wait("three test entities on A", lambda: len(test_ids(A)) >= 3, timeout=60)
    want = test_ids(A)

    # Band shared by both pads in every hop position: chunks [-2,6] x,
    # [-6,6] z, [-2,4] y — comparisons must be confined to it because the
    # players end on opposite pads (different full views).
    def snapshot(c):
        st = c.dump.last_state()
        band = lambda p: -2 * 62 <= p[0] < 7 * 62 and -6 * 62 <= p[2] < 7 * 62 and -2 * 62 <= p[1] < 5 * 62
        return (sorted(i["net_id"] for i in items_of(st) if band(i["pos"])),
                sorted(m["net_id"] for m in mobs_of(st) if band(m["pos"])))

    # Drag both players across the hysteresis boundary repeatedly (the two
    # pads are 4 chunks apart — each hop is a decisive ownership flip).
    # Natural mobs spawn/despawn inside the band between the two clients'
    # dump instants, so compare via a wait instead of one-shot snapshots.
    sa = None
    for step in range(3):
        for ax, bx in ((10, 260), (260, 10)):
            A.goto(ax, gy + 1.7, 10)
            B.goto(bx, gy + 1.7, 10)
            run.sleep_ticks(60)
            run.wait("entity sets match at hop %d" % step,
                     lambda: snapshot(A) == snapshot(B), timeout=60)
            sa = snapshot(A)
    missing = want - (set(sa[0]) | set(sa[1]))
    if missing:
        raise Fail("test entities lost after flips: %s" % (missing,))


def sc_natural_mobs(run, A, B):
    settle(run, A, B)
    run.wait("mobs present on A", lambda: len(mobs_of(A.dump.last_state())) > 0, timeout=240)

    # Entity visibility is clamped by each client's chunk view (render
    # distance 6 < NET_ENTITY_RADIUS_XZ): A covers chunks [-6,6]x, B covers
    # [-2,10]; z [-6,6] and y [-2,4] for both — compare inside the overlap.
    def mob_ids(c):
        return sorted(m["net_id"] for m in mobs_of(c.dump.last_state())
                      if -2 * 62 <= m["pos"][0] < 7 * 62 and
                         -6 * 62 <= m["pos"][2] < 7 * 62 and
                         -2 * 62 <= m["pos"][1] < 5 * 62)
    run.wait("same mob set", lambda: mob_ids(A) == mob_ids(B) and len(mob_ids(A)) > 0, timeout=120)
    for m in mobs_of(A.dump.last_state()) + mobs_of(B.dump.last_state()):
        if m["net_id"] == "0":
            raise Fail("mob without net_id while connected")
    owned = [m["net_id"] for m in mobs_of(A.dump.last_state())
             if not m["remote"] and -2 * 62 <= m["pos"][0] < 7 * 62]
    mirror_b = [m["net_id"] for m in mobs_of(B.dump.last_state())
                if m["remote"] and -2 * 62 <= m["pos"][0] < 7 * 62]
    if set(owned) != set(mirror_b):
        raise Fail("mob not remote on exactly one client")
    n0 = len(mob_ids(A))
    st0 = B.dump.last_state()
    run.sleep_ticks(100)
    if len(mob_ids(A)) != n0:
        raise Fail("mob count changed after settle: %d -> %d" % (n0, len(mob_ids(A))))
    # Mirror visual: a moving remote mob must advance its walk animation
    # (walk_dist is derived from streamed motion on mirrors).
    m0 = {m["net_id"]: m for m in mobs_of(st0)}
    moved = 0
    for m in mobs_of(B.dump.last_state()):
        old = m0.get(m["net_id"])
        if old and m["remote"] and dist(old["pos"], m["pos"]) > 0.3:
            moved += 1
            if m["walk_dist"] > old["walk_dist"]:
                break
    else:
        if moved:
            raise Fail("mirror mob walk phase not advancing while moving")


def sc_mob_hit_kill(run, A, B):
    gy = settle(run, A, B)
    B.cmd("mode survival")  # survival hits deal damage and spawn drops
    pre = {m["net_id"] for m in mobs_of(A.dump.last_state())}
    A.cmd("mob PIG 10.5 %d 10.5" % gy)
    run.wait("mob spawned on A",
             lambda: any(m["net_id"] not in pre for m in mobs_of(A.dump.last_state())), timeout=60)
    nid = next(m["net_id"] for m in mobs_of(A.dump.last_state()) if m["net_id"] not in pre)
    run.wait("mob on B", lambda: find_mob(B.dump.last_state(), nid) is not None, timeout=60)
    h0 = find_mob(A.dump.last_state(), nid)["health"]
    # Step A away from the mob so the survival drops aren't instantly picked
    # up by A's own player.
    A.goto(10.5, gy + 1.7, 18.5)
    run.sleep_ticks(10)
    for _ in range(10):
        B.cmd("hit %s" % nid)
        run.sleep_ticks(5)
        if find_mob(B.dump.last_state(), nid) is None:
            break
    # Death animation runs ~2s before the owner emits ENTITY_REMOVE(DIED).
    run.wait("mob removed on both",
             lambda: find_mob(A.dump.last_state(), nid) is None and find_mob(B.dump.last_state(), nid) is None,
             timeout=240)
    if h0 <= 0:
        raise Fail("mob spawned dead")
    # Survival kill: drops appear on both clients with identical net ids.
    run.wait("drops on both", lambda: len(items_of(A.dump.last_state())) > 0 and
             sorted(i["net_id"] for i in items_of(A.dump.last_state())) ==
             sorted(i["net_id"] for i in items_of(B.dump.last_state())), timeout=120)


def sc_cart_sync(run, A, B):
    """Empty-minecart sync: A's owned cart streams to B's mirror; B hits it
    (ENTITY_ACTION per hit), the owner breaks it on the third hit and the
    MINECART drop arrives through normal item sync."""
    gy = settle(run, A, B)
    # Straight rail run beside A's pad: chunk 0 is A-owned (so A simulates
    # the cart) and inside both clients' views (so B mirrors it).
    for x in range(10, 33):
        A.cmd("setblock %d %d 14 STONE" % (x, gy - 1))
        A.cmd("setblock %d %d 14 RAIL" % (x, gy))
    run.sleep_ticks(20)
    A.cmd("cart 10.5 %g 14.5 1.5 0" % (gy + 0.1))
    run.wait("cart on A", lambda: find_cart(A.dump.last_state()) is not None, timeout=60)
    nid = find_cart(A.dump.last_state())["net_id"]
    run.wait("cart mirror on B", lambda: find_cart(B.dump.last_state(), nid) is not None, timeout=60)
    # The spawn may land before A's role grant — wait for the adopt to flip
    # A's copy to simulated before asserting roles.
    run.wait("cart simulated on A", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(A.dump.last_state(), nid)["remote"] == 0), timeout=60)
    run.wait("cart mirrored on B", lambda: (
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid)["remote"] == 1), timeout=60)
    # The mirror dead-reckons + eases to the owner's streamed position while
    # the cart is running.
    run.wait("positions converge", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid) is not None and
        dist(find_cart(A.dump.last_state(), nid)["pos"],
             find_cart(B.dump.last_state(), nid)["pos"]) < 0.6), timeout=60)
    # B (survival) hits the mirror: each carthit sends ENTITY_ACTION, the
    # owner accumulates 1 damage per hit and breaks it on the third.
    B.cmd("mode survival")
    B.goto(20.5, gy + 1.7, 18.5)  # sees the track, out of pickup range
    for _ in range(12):
        B.cmd("carthit")
        run.sleep_ticks(6)
        if find_cart(A.dump.last_state(), nid) is None:
            break
    run.wait("cart gone on both", lambda: (
        find_cart(A.dump.last_state(), nid) is None and
        find_cart(B.dump.last_state(), nid) is None), timeout=60)
    # The break drops exactly one MINECART item, synced as an ordinary item.
    run.wait("minecart drop on both", lambda: (
        any(i["item_name"] == "MINECART" for i in items_of(A.dump.last_state())) and
        any(i["item_name"] == "MINECART" for i in items_of(B.dump.last_state()))), timeout=60)


def sc_cart_ride(run, A, B):
    """Ridden minecart: the RIDER simulates its cart. B mounts a cart on a
    powered golden run in A's chunk; the server hands the sim to B, A mirrors
    the moving cart and sees B's avatar seated in it, a competing mount is
    refused, and dismount hands the sim back to the chunk owner."""
    gy = settle(run, A, B)
    # Long straight run in A-owned chunk 0; a launched cart coasts across
    # it — B mounts it mid-run (the server doesn't care that it's rolling).
    # Stone bed first, THEN the rails: same-tick queue order is arbitrary,
    # and a rail applied before its support is rejected outright.
    for x in range(10, 46):
        A.cmd("setblock %d %d 14 STONE" % (x, gy - 1))
    run.sleep_ticks(2)
    for x in range(10, 46):
        A.cmd("setblock %d %d 14 RAIL" % (x, gy))
    run.sleep_ticks(20)
    B.goto(11.5, gy + 1.7, 15.5)  # sees the track, covers chunk 0
    A.cmd("cart 11.5 %g 14.5 1.5 0" % (gy + 0.1))
    run.wait("cart on A", lambda: find_cart(A.dump.last_state()) is not None, timeout=60)
    nid = find_cart(A.dump.last_state())["net_id"]
    run.wait("cart mirror on B", lambda: find_cart(B.dump.last_state(), nid) is not None, timeout=60)
    # Wait until the owner's state stream has reached B's mirror — the sim
    # handover keeps the local (dead-reckoned) pos/vel, so mounting before
    # the first state lands would take over a stale at-rest snapshot.
    run.wait("cart moving on B", lambda: (
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid)["pos"][0] > 12.0), timeout=60)
    # B mounts through the real click path: ENTITY_ACTION MOUNT, then the
    # server's COUNT state names B's session and completes the ride.
    B.cmd("ride")
    run.wait("B mounted", lambda: B.dump.last_state().get("riding_vehicle") == nid, timeout=60)
    # Sim handover: B simulates (remote=0), A mirrors (remote=1); both know
    # the rider session.
    run.wait("rider owns the sim", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(A.dump.last_state(), nid)["remote"] == 1 and
        find_cart(B.dump.last_state(), nid)["remote"] == 0 and
        find_cart(A.dump.last_state(), nid)["rider"] != 0 and
        find_cart(B.dump.last_state(), nid)["rider"] != 0), timeout=60)
    # The ridden cart runs under B's sim; A's mirror tracks the streamed
    # position (and actually moves, not just converges).
    run.wait("ridden cart moves on both", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(A.dump.last_state(), nid)["pos"][0] > 15.0 and
        dist(find_cart(A.dump.last_state(), nid)["pos"],
             find_cart(B.dump.last_state(), nid)["pos"]) < 1.5), timeout=120)
    # A sees B's avatar flagged seated at the cart.
    run.wait("B avatar seated on A", lambda: any(
        m.get("seated") == 1 and m.get("riding_vehicle") == nid and
        find_cart(A.dump.last_state(), nid) is not None and
        dist(m["pos"], find_cart(A.dump.last_state(), nid)["pos"]) < 1.5
        for m in avatar_mobs_of(A.dump.last_state())), timeout=60)
    # A's own ride attempt on the ridden cart is refused: nothing mounts,
    # the cart stays ridden by B.
    A.goto(21.5, gy + 1.7, 15.5)
    A.cmd("ride")
    run.sleep_ticks(30)
    if A.dump.last_state().get("riding_vehicle") != "0":
        raise Fail("A mounted an already-ridden cart")
    if find_cart(A.dump.last_state(), nid) is None or find_cart(A.dump.last_state(), nid)["rider"] == 0:
        raise Fail("A's refused mount cleared the rider")
    # B dismounts: COUNT=0 everywhere and the sim returns to chunk owner A.
    B.cmd("dismount")
    run.wait("B dismounted", lambda: B.dump.last_state().get("riding_vehicle") == "0", timeout=60)
    run.wait("cart riderless on both", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(A.dump.last_state(), nid)["rider"] == 0 and
        find_cart(B.dump.last_state(), nid)["rider"] == 0), timeout=60)
    run.wait("sim back on A", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(A.dump.last_state(), nid)["remote"] == 0 and
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid)["remote"] == 1), timeout=60)
    # A's avatar for B stands again.
    run.wait("B avatar standing on A", lambda: all(
        m.get("seated", 0) == 0 for m in avatar_mobs_of(A.dump.last_state())), timeout=60)


def sc_boat_ride(run, A, B):
    """Ridden oak boat: A builds a walled pool, spawns and mounts an
    oak_boat, then paddles it with pinned movement input — B sees the
    boat type, the streamed motion and A's avatar seated in it."""
    gy = settle(run, A, B)
    # 5x5 walled pool just east of A's pad: stone floor at gy-1, rim at
    # gy..gy+1, water two cells deep. setblock goes through the normal
    # player edit path (BLOCK_UPDATE), so order floor -> rim -> water.
    for dx in range(-2, 3):
        for dz in range(-2, 3):
            A.cmd("setblock %d %d %d STONE" % (18 + dx, gy - 1, 10 + dz))
    for d in range(-3, 4):
        for y in (gy, gy + 1):
            A.cmd("setblock %d %d %d STONE" % (18 + d, y, 7))
            A.cmd("setblock %d %d %d STONE" % (18 + d, y, 13))
            A.cmd("setblock %d %d %d STONE" % (15, y, 10 + d))
            A.cmd("setblock %d %d %d STONE" % (21, y, 10 + d))
    for dx in range(-2, 3):
        for dz in range(-2, 3):
            for y in (gy, gy + 1):
                A.cmd("setblock %d %d %d WATER" % (18 + dx, y, 10 + dz))
    run.sleep_ticks(30)
    B.goto(18.5, gy + 2.7, 14.5)  # sees the pool, covers A's chunk
    A.goto(18.5, gy + 2.7, 14.5)
    A.cmd("vehicle oak_boat 18.5 %g 10.5" % (gy + 2.2))
    run.wait("boat on A", lambda: find_cart(A.dump.last_state()) is not None, timeout=60)
    nid = find_cart(A.dump.last_state())["net_id"]
    run.wait("boat mirror on B", lambda: find_cart(B.dump.last_state(), nid) is not None, timeout=60)
    if find_cart(B.dump.last_state(), nid)["type"] != "oak_boat":
        raise Fail("boat type mismatch on B: %s" % find_cart(B.dump.last_state(), nid)["type"])
    # Wait for the boat to settle afloat before mounting.
    run.wait("boat settled", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        abs(find_cart(A.dump.last_state(), nid)["vel"][1]) < 0.01), timeout=60)
    # A mounts through the real click path, then paddles forward with the
    # movement pin — the ridden boat simulates on the rider's client.
    A.cmd("ride")
    run.wait("A mounted", lambda: A.dump.last_state().get("riding_vehicle") == nid, timeout=60)
    run.wait("rider owns the sim", lambda: (
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid)["rider"] != 0), timeout=60)
    p0 = find_cart(A.dump.last_state(), nid)["pos"]
    yaw0 = find_cart(A.dump.last_state(), nid)["yaw"]
    # Steering in open water: move's angleH maps to A/D (turn), the hull
    # yaw must change. A hull pressed against a wall can't rotate (the
    # hull must never turn into terrain), so turn before paddling.
    A.cmd("move 0.5 90")
    run.wait("boat turns on A", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        abs(find_cart(A.dump.last_state(), nid)["yaw"] - yaw0) > 15), timeout=120)
    A.cmd("move 1 0")
    run.wait("boat paddles on both", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid) is not None and
        dist(find_cart(A.dump.last_state(), nid)["pos"], p0) > 0.5 and
        dist(find_cart(A.dump.last_state(), nid)["pos"],
             find_cart(B.dump.last_state(), nid)["pos"]) < 1.5), timeout=120)
    A.cmd("move 0 0")
    # B sees A's avatar flagged seated at the boat.
    run.wait("A avatar seated on B", lambda: any(
        m.get("seated") == 1 and m.get("riding_vehicle") == nid and
        find_cart(B.dump.last_state(), nid) is not None and
        dist(m["pos"], find_cart(B.dump.last_state(), nid)["pos"]) < 1.5
        for m in avatar_mobs_of(B.dump.last_state())), timeout=60)
    # A dismounts: rider clears everywhere and the sim returns to the
    # chunk owner.
    A.cmd("dismount")
    run.wait("A dismounted", lambda: A.dump.last_state().get("riding_vehicle") == "0", timeout=60)
    run.wait("boat riderless on both", lambda: (
        find_cart(A.dump.last_state(), nid) is not None and
        find_cart(B.dump.last_state(), nid) is not None and
        find_cart(A.dump.last_state(), nid)["rider"] == 0 and
        find_cart(B.dump.last_state(), nid)["rider"] == 0), timeout=60)


def sc_hostile_targets_remote(run, A, B):
    gy = settle(run, A, B)
    A.cmd("time 140000")  # deep night (day = 172800 ticks; 13000 burned it)
    B.cmd("mode survival")  # survival + walking so the avatar is a real player
    B.cmd("peaceful off")   # only non-peaceful players are targetable
    run.sleep_ticks(30)
    # Zombie in A's chunk (A simulates it). B walks next to it — the mob is
    # A-owned, so melee lands as PLAYER_HIT on B.
    A.cmd("mob ZOMBIE 12.5 %d 10.5" % gy)
    run.wait("zombie on A", lambda: find_mob(A.dump.last_state(), type_name="zombie") is not None, timeout=60)
    B.goto(13.5, gy + 1.7, 10.5)
    run.wait("B gets hit", lambda: B.dump.has_event("player_hit_received"), timeout=180)


def sc_falling_block(run, A, B):
    gy = settle(run, A, B)
    A.cmd("fall SAND 12 %d 10" % (gy + 6))
    run.wait("body on B", lambda: len(bodies_of(B.dump.last_state())) > 0, timeout=30)
    run.wait("body lands", lambda: len(bodies_of(A.dump.last_state())) == 0 and
             len(bodies_of(B.dump.last_state())) == 0, timeout=90)
    pa = wait_probe(run, A, 12, gy, 10)
    pb = wait_probe(run, B, 12, gy, 10)
    if pa.get("block") != pb.get("block") or "SAND" not in pa.get("name", ""):
        raise Fail("landed block mismatch: %s vs %s" % (pa, pb))


def sc_tnt_explosion(run, A, B):
    gy = settle(run, A, B)
    # Blast at B's pad: an item B owns sits next to the TNT and must get
    # impulsed when B receives the remote EXPLOSION.
    A.cmd("setblock 262 %d 10 STONE" % gy)
    A.cmd("setblock 263 %d 10 STONE" % gy)
    run.sleep_ticks(10)
    B.cmd("drop GRAVEL 1 264.5 %d 10.5 0 0 0" % (gy + 1))
    run.wait("B-owned item on A", lambda: find_item(A.dump.last_state()) is not None, timeout=60)
    nid = find_item(A.dump.last_state())["net_id"]
    item0 = find_item(B.dump.last_state(), nid)
    A.cmd("tnt 262.5 %d 10.5" % (gy + 1))
    run.wait("body on B", lambda: len(bodies_of(B.dump.last_state())) > 0, timeout=30)
    # Mirror visual: the TNT fuse/blink clock must run locally on the mirror.
    f0 = bodies_of(B.dump.last_state())[0].get("fuse_left")
    run.sleep_ticks(20)
    f1 = bodies_of(B.dump.last_state())[0].get("fuse_left") if bodies_of(B.dump.last_state()) else None
    if f0 is None or f1 is None or f1 >= f0:
        raise Fail("mirror TNT fuse not ticking: %s -> %s" % (f0, f1))
    run.wait("explosion on B", lambda: B.dump.has_event("explosion_received"), timeout=120)
    run.wait("bodies gone", lambda: len(bodies_of(A.dump.last_state())) == 0 and
             len(bodies_of(B.dump.last_state())) == 0, timeout=60)
    pa = wait_probe(run, A, 262, gy, 10)
    pb = wait_probe(run, B, 262, gy, 10)
    if pa.get("block") != pb.get("block"):
        raise Fail("post-blast blocks differ: %s vs %s" % (pa, pb))
    item1 = find_item(B.dump.last_state(), nid)
    if item1 is not None and dist(item0["pos"], item1["pos"]) < 0.1:
        raise Fail("B-owned item not impulsed by remote blast")

    # A container destroyed by a blast drops its contents as item entities —
    # the writing client is A or B, so the combined loot count is what must
    # grow (ground items plus whatever gets collected).
    A.cmd("setblock 268 %d 10 CHEST" % gy)
    wait_block(run, A, 268, gy, 10, "CHEST")
    A.cmd("copen chest 268 %d 10" % gy)
    run.sleep_ticks(10)
    A.cmd("cset chest 268 %d 10 0 DIAMOND 5" % gy)
    wait_cslot(run, A, "chest", (268, gy, 10), 0, "DIAMOND", 5, desc="blast chest stocked")

    def diamonds():
        return loot_count(A.dump.last_state(), "DIAMOND") + loot_count(B.dump.last_state(), "DIAMOND")
    before = diamonds()
    A.cmd("tnt 268.5 %d 10.5" % (gy + 1))
    run.wait("blast loots the chest", lambda: diamonds() >= before + 5, timeout=120)
    wait_block(run, A, 268, gy, 10, "AIR")


def sc_piston_mover(run, A, B):
    """Piston slides sync through the generic body path: A powers a piston
    inside B's chunk — B (the chunk OWNER) runs the slide, so B sees
    MOVING_PISTON cells locally while A gets the mirror BODY_PISTON — then
    the landed head + stone; on unpower the base itself is MOVING_PISTON
    mid-retract, then lands as the retracted piston."""
    gy = settle(run, A, B)
    base, src, dst, power = (260, gy, 10), (260, gy, 11), (260, gy, 12), (260, gy, 9)
    A.cmd("setblock %d %d %d PISTON" % base)
    A.cmd("setblock %d %d %d STONE" % src)
    wait_block(run, B, *base, "PISTON")
    wait_block(run, B, *src, "STONE")

    def probe_names(c, x, y, z, secs):
        """Tight-probe `pos` for `secs`; returns the distinct block names in
        the order they were observed."""
        seen = []
        deadline = time.time() + secs
        while time.time() < deadline:
            c.cmd("probe %d %d %d" % (x, y, z))
            time.sleep(0.03)
            c.dump.poll()
            for e in c.dump.events:
                d = e.get("detail", {})
                if e.get("name") == "probe" and d.get("pos") == [x, y, z]:
                    name = d.get("name")
                    if not seen or seen[-1] != name:
                        seen.append(name)
        return seen

    def piston_bodies(c):
        """kind-2 (BODY_PISTON) entries ever dumped by client c."""
        c.dump.poll()
        return [b for st in c.dump.states for b in bodies_of(st) if b.get("kind") == 2]

    # --- extend: the pushed cell and the head slide as MOVING_PISTON ------
    A.cmd("setblock %d %d %d REDSTONE_BLOCK" % power)
    seen_dst = probe_names(B, *dst, 2.0)
    if "MOVING_PISTON" not in seen_dst:
        raise Fail("B never saw MOVING_PISTON at the pushed cell: %s" % seen_dst)
    movers = [b for b in piston_bodies(A) if b.get("remote") == 1]
    if not movers:
        raise Fail("A saw no mirror BODY_PISTON during the slide")
    wait_block(run, B, *src, "PISTON_ARM_COLLISION", timeout=90)
    wait_block(run, B, *dst, "STONE", timeout=30)
    if "STONE" not in seen_dst or seen_dst[-1] != "STONE":
        raise Fail("B's pushed cell did not land as STONE: %s" % seen_dst)

    # --- retract: the base cell itself slides as MOVING_PISTON ------------
    A.cmd("setblock %d %d %d AIR" % power)
    seen_base = probe_names(B, *base, 2.0)
    if "MOVING_PISTON" not in seen_base:
        raise Fail("B never saw the retracting base as MOVING_PISTON: %s" % seen_base)
    wait_block(run, B, *base, "PISTON", timeout=90)
    if seen_base[-1] != "PISTON":
        raise Fail("B's base did not land as PISTON: %s" % seen_base)


def sc_tnt_handover(run, A, B):
    gy = settle(run, A, B)
    B.cmd("setblock 260 %d 10 STONE" % gy)
    run.sleep_ticks(10)
    A.cmd("tnt 260.5 %d 10.5" % (gy + 1))
    run.wait("body on B", lambda: len(bodies_of(B.dump.last_state())) > 0, timeout=30)
    run.sleep_ticks(10)
    A.quit()
    run.wait("B adopts body", lambda: B.dump.has_event("entity_transfer"), timeout=60)
    # B is now the simulating owner: the fuse completes locally on B (no
    # explosion_received — that event is for *other* clients). The body is
    # consumed by the rescheduled TntExplodeEvent.
    run.wait("body gone on B", lambda: len(bodies_of(B.dump.last_state())) == 0, timeout=240)
    p = wait_probe(run, B, 260, gy, 10)
    if "STONE" in p.get("name", ""):
        raise Fail("stone survived adopted TNT: %s" % (p,))
    # Third client joins after the fact and sees the same block.
    C = run.client("C", POS_C)
    run.wait_ready(C)
    pc = wait_probe(run, C, 260, gy, 10)
    if p.get("block") != pc.get("block"):
        raise Fail("late joiner sees different block: %s vs %s" % (p, pc))


def sc_arrow_shoot(run, A, B):
    """Bow arrow: the shooter simulates, the peer mirrors — spawn relay,
    block sticking, anchor release and owner walk-over pickup."""
    gy = settle(run, A, B)
    A.cmd("mode survival")  # pickup feeds the survival inventory
    # Wall at x=20 plus a runway row so the released arrow lands on stone.
    for x in range(13, 22):
        A.cmd("setblock %d %d 10 STONE" % (x, gy - 1))
    for y in range(gy, gy + 3):
        A.cmd("setblock 20 %d 10 STONE" % y)
    run.sleep_ticks(10)
    A.cmd("shoot 14.5 %f 10.5 1 0 0" % (gy + 1.0))
    run.wait("arrow on A", lambda: find_arrow(A.dump.last_state()) is not None, timeout=30)
    run.wait("arrow mirror on B", lambda: find_arrow(B.dump.last_state()) is not None, timeout=60)
    run.wait("arrow stuck on both", lambda: (
        (find_arrow(A.dump.last_state()) or {}).get("stuck") == 1 and
        (find_arrow(B.dump.last_state()) or {}).get("stuck") == 1), timeout=120)
    a, b = find_arrow(A.dump.last_state()), find_arrow(B.dump.last_state())
    if a["net_id"] != b["net_id"]:
        raise Fail("net_id mismatch %s vs %s" % (a["net_id"], b["net_id"]))
    if a["remote"] != 0 or b["remote"] != 1:
        raise Fail("role flags wrong: A.remote=%s B.remote=%s" % (a["remote"], b["remote"]))
    # The mirror eases toward the streamed pose (0.35/tick), so the first
    # dump showing stuck=1 can still lag the final pos — wait out the ease
    # rather than asserting on the first sighting.
    def mirror_converged():
        aa = find_arrow(A.dump.last_state())
        bb = find_arrow(B.dump.last_state())
        return aa is not None and bb is not None and dist(aa["pos"], bb["pos"]) <= 0.5
    run.wait("stuck mirror converged", mirror_converged, timeout=60)
    nid = a["net_id"]
    # Breaking the anchor cell releases the arrow; it drops and re-sticks
    # on the runway top on both clients.
    A.cmd("setblock %d %d %d AIR" % tuple(a["stuck_cell"]))
    run.wait("arrow drops to runway", lambda: (
        find_arrow(A.dump.last_state(), nid) is not None and
        find_arrow(A.dump.last_state(), nid)["pos"][1] < gy + 0.5), timeout=120)
    run.wait("re-stuck on both", lambda: (
        (find_arrow(A.dump.last_state(), nid) or {}).get("stuck") == 1 and
        (find_arrow(B.dump.last_state(), nid) or {}).get("stuck") == 1), timeout=60)
    # Only the sim owner picks up: A walks over the shaft, the mirror dies
    # via ENTITY_REMOVE and an ARROW lands in A's inventory.
    p = find_arrow(A.dump.last_state(), nid)["pos"]
    A.goto(p[0], gy + 1.7, p[2])
    run.wait("arrow picked up on both", lambda: (
        find_arrow(A.dump.last_state(), nid) is None and
        find_arrow(B.dump.last_state(), nid) is None), timeout=60)
    run.wait("A inventory has ARROW", lambda: inv_count(A.dump.last_state(), "ARROW") >= 1, timeout=30)


def sc_arrow_mob_hit(run, A, B):
    """A viewer's arrow hitting an owner-side mob: the sim raycasts the
    mirror, ENTITY_ACTION lands the damage on the owner, the hurt state
    streams back."""
    gy = settle(run, A, B)
    B.cmd("mode survival")  # ARROW_DAMAGE (9) wounds the 10hp pig, no kill
    pre = {m["net_id"] for m in mobs_of(A.dump.last_state())}
    A.cmd("mob PIG 14.5 %d 10.5" % gy)
    run.wait("pig on A", lambda: any(
        m["net_id"] not in pre for m in mobs_of(A.dump.last_state())), timeout=60)
    nid = next(m["net_id"] for m in mobs_of(A.dump.last_state()) if m["net_id"] not in pre)
    run.wait("pig on B", lambda: find_mob(B.dump.last_state(), nid) is not None, timeout=60)
    h0 = find_mob(A.dump.last_state(), nid)["health"]

    def pig_hurt():
        ma = find_mob(A.dump.last_state(), nid)
        mb = find_mob(B.dump.last_state(), nid)
        return ma is not None and mb is not None and ma["health"] < h0 and mb["health"] < h0

    # Pigs wander — re-aim at the streamed position each attempt.
    for _ in range(5):
        m = find_mob(B.dump.last_state(), nid)
        if m is None:
            break
        B.cmd("shoot %f %f %f -1 0.02 0" % (m["pos"][0] + 4.0, m["pos"][1] + 0.5, m["pos"][2]))
        try:
            run.wait("pig hurt on both", pig_hurt, timeout=90)
            break
        except Fail:
            continue
    else:
        raise Fail("arrow never hit the pig")
    run.wait("arrow consumed", lambda: len(arrows_of(A.dump.last_state())) == 0 and
             len(arrows_of(B.dump.last_state())) == 0, timeout=60)


def sc_arrow_handover(run, A, B):
    """Sim disconnect: the stuck arrow's chunk owner adopts it via
    ENTITY_TRANSFER; a late joiner mirrors the parked state."""
    gy = settle(run, A, B)
    for y in range(gy, gy + 3):
        A.cmd("setblock 20 %d 10 STONE" % y)
    run.sleep_ticks(10)
    A.cmd("shoot 14.5 %f 10.5 1 0 0" % (gy + 1.0))
    run.wait("arrow stuck on both", lambda: (
        (find_arrow(A.dump.last_state()) or {}).get("stuck") == 1 and
        (find_arrow(B.dump.last_state()) or {}).get("stuck") == 1), timeout=120)
    nid = find_arrow(A.dump.last_state())["net_id"]
    A.quit()
    run.wait("B adopts arrow", lambda: (
        find_arrow(B.dump.last_state(), nid) is not None and
        find_arrow(B.dump.last_state(), nid)["remote"] == 0), timeout=90)
    b = find_arrow(B.dump.last_state(), nid)
    if b["stuck"] != 1:
        raise Fail("adopted arrow lost stuck state: %s" % (b,))
    # A late joiner mirrors the same parked arrow.
    C = run.client("C", POS_C)
    run.wait_ready(C)
    run.wait("C mirrors arrow", lambda: (
        find_arrow(C.dump.last_state(), nid) is not None and
        find_arrow(C.dump.last_state(), nid)["remote"] == 1 and
        find_arrow(C.dump.last_state(), nid)["stuck"] == 1), timeout=120)


def sc_persistence(run, A, B):
    gy = settle(run, A, B)
    A.cmd("drop DIRT 3 10.5 %d 10.5" % gy)
    A.cmd("mob COW 12.5 %d 10.5" % gy)
    A.goto(10.5, gy + 1.7, 18.5)
    run.wait("entities live", lambda: find_item(A.dump.last_state()) is not None and
             find_mob(A.dump.last_state(), type_name="cow") is not None, timeout=60)
    run.sleep_ticks(20)
    for c in list(run.clients.values()):
        c.quit()
    run.sleep_ticks(10)
    run.restart_server()
    C = run.client("C", (30.0, 90.0, 10.0))
    run.wait_ready(C)
    run.wait("restored entities", lambda: find_item(C.dump.last_state()) is not None and
             find_mob(C.dump.last_state(), type_name="cow") is not None, timeout=120)
    it = find_item(C.dump.last_state())
    if it["count"] != 3:
        raise Fail("restored item count %d, want 3" % it["count"])


def sc_natural_persist(run, A, B):
    NATURAL = 1 << 9

    def naturals(c):
        return [m for m in mobs_of(c.dump.last_state()) if m["net_flags"] & NATURAL]

    def mobs_files():
        d = os.path.join(run.dir, "server_home", ".repgame", "Server1")
        return sorted(f for f in os.listdir(d) if f.startswith("mobs_")) if os.path.isdir(d) else []

    def natural_home(nid):
        v = int(nid)

        def se(bits, n):
            bits &= (1 << n) - 1
            m = 1 << (n - 1)
            return (bits ^ m) - m
        return (se(v >> 35, 21), se(v >> 6, 8), se(v >> 14, 21))

    # No settle(): its stone pads are player edits, and any natural mob
    # ticking in a player-edited chunk is legitimately pen-rule TOUCHED —
    # so pristine persistence can only be asserted where nothing was ever
    # edited. Pin the cameras over untouched terrain and take settle()'s
    # coverage wait instead.
    A.goto(10.5, 101.7, 10.5)
    B.goto(260.5, 101.7, 10.5)
    full = (2 * 6 + 1) * (2 * 3 + 1) * (2 * 6 + 1)
    run.wait("full role coverage", lambda: all(
        c.dump.last_state() is not None and
        sum(c.dump.last_state()["roles"].values()) >= full
        for c in (A, B)), timeout=300)
    run.sleep_ticks(80)
    run.wait("natural mobs on A", lambda: len(naturals(A)) > 0, timeout=240)
    # Pristine naturals are recreated by the deterministic roll — last
    # client disconnect flushes every covered chunk and must leave no
    # mobs_ file behind.
    for c in list(run.clients.values()):
        c.quit()
    run.sleep_ticks(60)
    time.sleep(2)
    if mobs_files():
        raise Fail("pristine naturals left mobs_ files: %s" % mobs_files()[:8])

    # Rejoin and hit a natural mob: the hit marks it TOUCHED, so its home
    # chunk must gain a mobs_ file (record + tombstoned roll index) once
    # the client disconnects and the server flushes.
    C = run.client("C", POS_A)
    run.wait_ready(C)
    run.wait("natural mobs on C", lambda: len(naturals(C)) > 0, timeout=240)
    victim = naturals(C)[0]
    nid = victim["net_id"]
    hx, hy, hz = natural_home(nid)
    C.cmd("mode survival")  # a real 4-damage hit, not the creative insta-kill
    C.cmd("hit %s" % nid)
    run.sleep_ticks(40)  # ENTITY_STATE carries TOUCHED to the server
    C.quit()
    want = "mobs_%d_%d_%d" % (hx, hy, hz)
    run.wait("mobs file for home chunk", lambda: want in mobs_files(), timeout=30)


def chunk_of_block(x, y, z):
    return [int(math.floor(x / 62.0)), int(math.floor(y / 62.0)),
            int(math.floor(z / 62.0))]


def owner_of(run, A, B, x, y, z):
    """Which of the two clients holds OWNER for the pos's chunk (2=OWNER)."""
    cx, cy, cz = chunk_of_block(x, y, z)
    ra = role_of(run, A, cx, cy, cz)
    rb = role_of(run, B, cx, cy, cz)
    if ra == 2:
        return A, B
    if rb == 2:
        return B, A
    raise Fail("neither client owns chunk %s (a=%s b=%s)" % ([cx, cy, cz], ra, rb))


def sc_containers(run, A, B):
    """Unified CONTAINER_* sync under the v28 lease model: the chunk's
    OWNER client claims the container lease and simulates/uploads the
    contents; visitors see relays, edit through CONTAINER_OP CAS ops, an
    unsubscribed write is rejected and self-heals, breaking loots the
    lease holder's copy, and contents persist across a server restart."""
    gy = settle(run, A, B)
    cx, cy, cz = 135, gy, 10  # chunk 2 — inside both clients' view radii
    owner, visitor = owner_of(run, A, B, cx, cy, cz)

    owner.cmd("setblock %d %d %d STONE" % (cx, cy - 1, cz))
    owner.cmd("setblock %d %d %d CHEST" % (cx, cy, cz))
    wait_block(run, A, cx, cy, cz, "CHEST")
    wait_block(run, B, cx, cy, cz, "CHEST")

    # Both subscribe; each gets the authoritative CONTENTS snapshot.
    A.cmd("copen chest %d %d %d" % (cx, cy, cz))
    B.cmd("copen chest %d %d %d" % (cx, cy, cz))
    run.sleep_ticks(20)

    # The lease holder's write lands locally and rides the dirty STATE
    # upload to the server, which relays CONTENTS to the visitor.
    owner.cmd("cset chest %d %d %d 3 STONE 7" % (cx, cy, cz))
    wait_cslot(run, owner, "chest", (cx, cy, cz), 3, "STONE", 7, desc="owner write")
    db = wait_cslot(run, visitor, "chest", (cx, cy, cz), 3, "STONE", 7, desc="visitor relayed write")
    if db.get("rev", 0) < 1:
        raise Fail("visitor saw no revision bump: %s" % db)

    # A visitor edit is an optimistic write + CAS op routed to the holder;
    # the holder's STATE upload then relays it back to the visitor.
    visitor.cmd("cset chest %d %d %d 5 GOLD_BLOCK 3" % (cx, cy, cz))
    wait_cslot(run, owner, "chest", (cx, cy, cz), 5, "GOLD_BLOCK", 3,
               desc="holder applies visitor CAS", timeout=90)

    # Unauthorized write: C writes to a chest it never opened — the server
    # rejects the CAS and pushes the authoritative snapshot; C's
    # optimistic copy self-heals back to empty.
    fx, fy, fz = 135, gy, 12
    owner.cmd("setblock %d %d %d STONE" % (fx, fy - 1, fz))
    owner.cmd("setblock %d %d %d CHEST" % (fx, fy, fz))
    C = run.client("C", (260.0, 90.0, 12.0))
    run.wait_ready(C)
    wait_block(run, C, fx, fy, fz, "CHEST")
    C.cmd("cset chest %d %d %d 0 GOLD_BLOCK 99" % (fx, fy, fz))
    wait_cslot(run, C, "chest", (fx, fy, fz), 0, None, desc="unauthorized write corrected")

    # Loot-on-break: the lease holder loots — breaking the chest spills
    # its contents as item entities (collected by whoever's nearby).
    before = loot_count(A.dump.last_state(), "STONE") + loot_count(B.dump.last_state(), "STONE")
    owner.cmd("setblock %d %d %d AIR" % (cx, cy, cz))
    run.wait("loot snapshot drops the contents",
             lambda: loot_count(A.dump.last_state(), "STONE") + loot_count(B.dump.last_state(), "STONE") >= before + 7, timeout=60)

    # Double chest: two same-yaw CHESTs placed side by side merge into a
    # latch pair — at yaw 0 the cell at -x is the pair's LEFT half. Each
    # half keeps its own 27-slot subscription, edits on either relay to
    # every viewer, and breaking one half loots only that half while the
    # survivor reverts to a plain chest keeping its inventory.
    dx, dy, dz = 137, gy, 10
    owner.cmd("setblock %d %d %d CHEST" % (dx, dy, dz))
    wait_block(run, A, dx, dy, dz, "CHEST")
    owner.cmd("setblock %d %d %d CHEST" % (dx + 1, dy, dz))
    wait_block(run, A, dx, dy, dz, "DOUBLE_CHEST_LEFT_LATCH")
    wait_block(run, B, dx + 1, dy, dz, "DOUBLE_CHEST_RIGHT_LATCH")

    A.cmd("copen chest %d %d %d" % (dx, dy, dz))
    A.cmd("copen chest %d %d %d" % (dx + 1, dy, dz))
    B.cmd("copen chest %d %d %d" % (dx, dy, dz))
    B.cmd("copen chest %d %d %d" % (dx + 1, dy, dz))
    run.sleep_ticks(20)

    owner.cmd("cset chest %d %d %d 0 DIAMOND 2" % (dx, dy, dz))
    wait_cslot(run, visitor, "chest", (dx, dy, dz), 0, "DIAMOND", 2, desc="left half relays")
    visitor.cmd("cset chest %d %d %d 1 EMERALD 4" % (dx + 1, dy, dz))
    wait_cslot(run, owner, "chest", (dx + 1, dy, dz), 1, "EMERALD", 4,
               desc="right half relays", timeout=90)

    before = loot_count(A.dump.last_state(), "EMERALD") + loot_count(B.dump.last_state(), "EMERALD")
    owner.cmd("setblock %d %d %d AIR" % (dx + 1, dy, dz))
    run.wait("half break loots only its own slots",
             lambda: loot_count(A.dump.last_state(), "EMERALD") + loot_count(B.dump.last_state(), "EMERALD") >= before + 4, timeout=60)
    wait_block(run, A, dx, dy, dz, "CHEST")
    wait_block(run, B, dx, dy, dz, "CHEST")
    wait_cslot(run, A, "chest", (dx, dy, dz), 0, "DIAMOND", 2, desc="survivor keeps contents")

    # Furnace: the lease holder ticks it — the sim_write_block lit swap
    # propagates LIT_FURNACE to everyone, progress aux rides the STATE
    # upload, and a server restart keeps the burn for the next owner.
    owner.cmd("setblock %d %d %d FURNACE" % (cx, cy, cz))
    wait_block(run, owner, cx, cy, cz, "FURNACE")
    owner.cmd("copen furnace %d %d %d" % (cx, cy, cz))
    owner.cmd("cset furnace %d %d %d 0 RAW_IRON 1" % (cx, cy, cz))  # input
    owner.cmd("cset furnace %d %d %d 1 COAL 1" % (cx, cy, cz))      # fuel
    wait_block(run, owner, cx, cy, cz, "LIT_FURNACE", timeout=90)
    wait_block(run, visitor, cx, cy, cz, "LIT_FURNACE", timeout=60)
    df = wait_cslot(run, owner, "furnace", (cx, cy, cz), 0, "RAW_IRON", 1, desc="burning input")
    if not df.get("aux") or df["aux"][1] <= 0:
        raise Fail("furnace not burning on holder: aux=%s" % df.get("aux"))

    # Persistence: a server restart flushes the store; the fresh client's
    # OWNER grant -> CLAIM -> LEASE hands it the still-burning furnace.
    for c in list(run.clients.values()):
        c.quit()
    run.sleep_ticks(10)
    run.restart_server()
    D = run.client("D", (140.0, 90.0, 10.0))
    run.wait_ready(D)
    wait_probe(run, D, cx, cy, cz)
    D.cmd("copen furnace %d %d %d" % (cx, cy, cz))
    dd = wait_cslot(run, D, "furnace", (cx, cy, cz), 0, "RAW_IRON", 1, desc="persisted input")
    if not dd.get("aux") or dd["aux"][1] <= 0:
        raise Fail("persisted furnace lost its burn: aux=%s" % dd.get("aux"))


def hopper_item_total(c, hpos, cpos):
    """STICK count in the (hopper, chest) pair as `c` sees it."""
    tot = 0
    d = cprobe(c, "hopper", *hpos)
    if d:
        tot += sum(s["count"] for s in d.get("slots", []) if s["name"] == "STICK")
    d = cprobe(c, "chest", *cpos)
    if d:
        tot += sum(s["count"] for s in d.get("slots", []) if s["name"] == "STICK")
    return tot


def sc_hopper_chain_owner(run, A, B):
    """A hopper chain inside one client's owned chunk: chest -> hopper ->
    chest moves one item per 8 gt, fully client-simulated under the lease,
    with the dirty STATE upload keeping the visitor's view in step."""
    gy = settle(run, A, B)
    hx, hz = 135, 20  # chunk 2
    owner, visitor = owner_of(run, A, B, hx, gy, hz)
    hy = gy
    top, mid, bot = (hx, hy + 2, hz), (hx, hy + 1, hz), (hx, hy, hz)
    owner.cmd("setblock %d %d %d CHEST" % bot)
    owner.cmd("setblock %d %d %d HOPPER 5" % mid)   # spout down
    owner.cmd("setblock %d %d %d CHEST" % top)
    wait_block(run, owner, *mid, "HOPPER")
    visitor.cmd("copen chest %d %d %d" % bot)
    owner.cmd("cset chest %d %d %d 0 STICK 4" % top)
    # 4 sticks at 1/8gt plus pull/push phases — generous bound.
    wait_cslot(run, owner, "chest", bot, 0, "STICK", 4, desc="chain drains into bottom chest", timeout=150)
    wait_cslot(run, owner, "chest", top, 0, None, desc="top chest empty")
    # The visitor's subscribed view caught up through the relays.
    wait_cslot(run, visitor, "chest", bot, 0, "STICK", 4, desc="visitor sees bottom chest", timeout=60)


def sc_hopper_cross_owner(run, A, B):
    """A hopper on one client's side of the ownership border pushes into a
    chest on the other side: the push is a CONTAINER_OP INSERT routed to
    the chest's lease holder. Item totals stay conserved."""
    gy = settle(run, A, B)
    # Find the ownership boundary along x in row z=10, y-chunk of the pads.
    cy = chunk_of_block(10, gy, 10)[1]
    boundary = None  # (block x of the boundary cell in the left chunk)
    for cxi in range(0, 8):
        ra = role_of(run, A, cxi, cy, 0)
        rb = role_of(run, B, cxi, cy, 0)
        rn = role_of(run, A, cxi + 1, cy, 0)
        rn_b = role_of(run, B, cxi + 1, cy, 0)
        left_owner = A if ra == 2 else B if rb == 2 else None
        right_owner = A if rn == 2 else B if rn_b == 2 else None
        if left_owner is not None and right_owner is not None and left_owner is not right_owner:
            boundary = (cxi, left_owner, right_owner)
            break
    if boundary is None:
        raise Fail("no ownership boundary found along x")
    cxi, left_owner, right_owner = boundary
    hz = 10
    if left_owner is A:
        # A's hopper at the right edge of its chunk spouts +x into B's chest.
        hx, cx, rot = (cxi + 1) * 62 - 1, (cxi + 1) * 62, 3
    else:
        # A owns the right chunk: hopper at its left edge spouts -x.
        hx, cx, rot = (cxi + 1) * 62, (cxi + 1) * 62 - 1, 1
    owner, visitor = A, B
    hy = gy
    visitor.cmd("setblock %d %d %d CHEST" % (cx, hy, hz))
    wait_block(run, visitor, cx, hy, hz, "CHEST")
    owner.cmd("setblock %d %d %d HOPPER %d" % (hx, hy, hz, rot))
    wait_block(run, owner, hx, hy, hz, "HOPPER")
    owner.cmd("cset hopper %d %d %d 0 STICK 3" % (hx, hy, hz))
    # Items leave the hopper and appear in the foreign chest — nothing
    # created or lost across the lease boundary.
    wait_cslot(run, visitor, "chest", (cx, hy, hz), 0, "STICK", 3,
               desc="cross-owner chest full", timeout=200)
    wait_cslot(run, owner, "hopper", (hx, hy, hz), 0, None, desc="hopper drained")


def sc_hopper_empty_pull_owner(run, A, B):
    """An EMPTY placed hopper — never cset, so never dirty, never
    uploaded, no store entry anywhere — still ticks under the lease
    (the chunk-diff apply emplaces its entry and the LEASE's replace
    keeps it). Also: the holder's local slot write survives the server's
    CONTENTS answer to its own OPEN (leased-chunk snapshots don't
    overwrite the holder's World)."""
    gy = settle(run, A, B)
    hx, hz = 135, 20  # chunk 2
    owner, visitor = owner_of(run, A, B, hx, gy, hz)
    hy = gy
    top, mid, bot = (hx, hy + 2, hz), (hx, hy + 1, hz), (hx, hy, hz)
    owner.cmd("setblock %d %d %d CHEST" % bot)
    owner.cmd("setblock %d %d %d HOPPER 5" % mid)   # empty, spout down
    owner.cmd("setblock %d %d %d CHEST" % top)
    wait_block(run, owner, *mid, "HOPPER")
    owner.cmd("cset chest %d %d %d 0 STICK 4" % top)
    # The never-uploaded hopper still pulls and pushes under the lease.
    wait_cslot(run, owner, "chest", bot, 0, "STICK", 4, desc="empty hopper chain drains", timeout=200)
    wait_cslot(run, owner, "chest", top, 0, None, desc="top chest empty")
    # Holder-side CONTENTS suppression: a local write right before OPEN —
    # the server's snapshot answer must not clobber the holder's truth.
    owner.cmd("cset chest %d %d %d 1 GOLD_BLOCK 9" % bot)
    owner.cmd("copen chest %d %d %d" % bot)
    run.sleep_ticks(10)
    d = cprobe(owner, "chest", *bot)
    s1 = cslot(d, 1)
    if s1 is None or s1["name"] != "GOLD_BLOCK" or s1["count"] != 9:
        raise Fail("store CONTENTS clobbered the holder's local edit: slot1=%s" % (s1,))


def sc_hopper_pull_cross_owner(run, A, B):
    """An EMPTY hopper just below a y-chunk ownership boundary pulls from
    the chest directly above it in the other client's chunk: the EXTRACT
    op authorizes off the recorded HOPPER block (the empty hopper has no
    store entry) and routes to the chest's lease holder."""
    gy = settle(run, A, B)
    # Find a y-boundary: a chunk whose upper neighbour is owned by the
    # other client (scan the pad row z=10 -> cz=0).
    pair = None
    for cxi in range(0, 8):
        for cyi in range(0, 4):
            la = role_of(run, A, cxi, cyi, 0)
            lb = role_of(run, B, cxi, cyi, 0)
            ua = role_of(run, A, cxi, cyi + 1, 0)
            ub = role_of(run, B, cxi, cyi + 1, 0)
            lower = A if la == 2 else B if lb == 2 else None
            upper = A if ua == 2 else B if ub == 2 else None
            if lower is not None and upper is not None and lower is not upper:
                pair = (cxi, cyi, lower, upper)
                break
        if pair is not None:
            break
    if pair is None:
        raise Fail("no y ownership boundary found")
    cxi, cyi, lower, upper = pair
    hx, hz = cxi * 62 + 30, 10
    hy = (cyi + 1) * 62 - 1      # top cell of the lower chunk
    hx2, hy2 = hx, hy + 1        # bottom cell of the upper chunk
    lower.cmd("setblock %d %d %d HOPPER 5" % (hx, hy, hz))   # empty hopper
    wait_block(run, lower, hx, hy, hz, "HOPPER")
    upper.cmd("setblock %d %d %d CHEST" % (hx2, hy2, hz))
    wait_block(run, lower, hx2, hy2, hz, "CHEST")
    upper.cmd("cset chest %d %d %d 0 STICK 3" % (hx2, hy2, hz))
    # The empty border hopper extracts across the ownership line.
    wait_cslot(run, lower, "hopper", (hx, hy, hz), 0, "STICK", 3,
               desc="empty border hopper pulls cross-owner", timeout=200)
    d = cprobe(upper, "chest", hx2, hy2, hz)
    if cslot(d, 0) is not None:
        raise Fail("source chest not drained: %s" % (cslot(d, 0),))


def boxprobe(c, x0, y0, z0, x1, y1, z1, timeout=10):
    """Issue one boxprobe and poll for the matching event; returns the
    newest detail for this box, or None on timeout."""
    base = len(c.dump.events)
    c.cmd("boxprobe %d %d %d %d %d %d" % (x0, y0, z0, x1, y1, z1))
    end = time.time() + timeout
    while time.time() < end:
        c.dump.poll()
        hits = [e for e in c.dump.events[base:]
                if e.get("name") == "boxprobe"
                and e.get("detail", {}).get("box") == [x0, y0, z0, x1, y1, z1]]
        if hits:
            return hits[-1]["detail"]
        time.sleep(0.05)
    return None


def chest_slots_nonempty(d):
    return sum(1 for sl in (d or {}).get("slots", []) if sl and sl.get("count", 0) > 0)


def sc_fortress_seed(run, A, B):
    """Fortress-chest seeding (SEED flag): a chest rolled client-side by
    StructureGen::place_fortress_loot is kept through the holder's LEASE
    apply and uploaded flagged SEED, so the server's store learns it.
    Proof: after the seeder quits, the surviving client's LEASE snapshot
    still carries the loot — without the seed upload the snapshot would
    be empty and the replace would erase the chest."""
    A.cmd("chat /fly on")
    A.cmd("chat /nether")
    run.wait("A in nether band",
             lambda: (A.dump.last_state() or {}).get("pos", [0, 0, 0])[1] < -2000,
             timeout=180)

    # Find a fortress chest in the loaded neighbourhood: fortresses roll
    # ~1 per 384-block cell with decks ~world y -5858..-5835; scan a
    # y-slice over the surroundings, hopping +x until one shows.
    chest = None
    for hop in range(8):
        p = (A.dump.last_state() or {}).get("pos", [0, 0, 0])
        px, pz = int(p[0]), int(p[2])
        for bx in range(px - 93, px + 94, 62):
            for bz in range(pz - 93, pz + 94, 62):
                d = boxprobe(A, bx, -5870, bz, bx + 61, -5821, bz + 61)
                if d is None:
                    continue
                for cell in d.get("cells", []):
                    if cell.get("name") == "CHEST":
                        chest = cell["pos"]
                        break
                if chest is not None:
                    break
            if chest is not None:
                break
        if chest is not None:
            break
        nx, ny, nz = px + 300, float(p[1]), float(pz)
        A.goto(nx, ny, nz)
        run.wait("hop %d landed" % hop,
                 lambda t=(nx, ny, nz): dist((A.dump.last_state() or {}).get("pos", [0, 0, 0]), t) < 5,
                 timeout=60)
        run.sleep_ticks(60)  # let the new chunks stream in
    if chest is None:
        raise Fail("no fortress chest found within scan range")
    cx, cy, cz = chest
    # A must own the chest's chunk to hold its lease (it covered it first).
    run.wait("A owns the chest chunk",
             lambda: role_of(run, A, *chunk_of_block(cx, cy, cz)) == 2, timeout=60)

    # A second client spawns pinned right at the chest (REPGAME_FLY pins
    # work cross-dimension — the spawn pos is already band-y). Its local
    # roll fills the same chest identically, so it's non-empty on both.
    C = run.client("C", (cx + 1.5, cy + 3.0, cz + 0.5))
    run.wait_ready(C)
    wait_block(run, C, cx, cy, cz, "CHEST", timeout=120)
    run.wait("C sees rolled loot",
             lambda: chest_slots_nonempty(cprobe(C, "chest", cx, cy, cz)) > 0, timeout=60)

    # The seeder quits: its RELEASE uploads the store state, C gains the
    # OWNER grant -> CLAIM -> LEASE. With the seed applied, the snapshot
    # still carries the loot and C's replace preserves the chest.
    A.quit()
    run.wait("C owns the chest chunk",
             lambda: role_of(run, C, *chunk_of_block(cx, cy, cz)) == 2, timeout=120)
    run.sleep_ticks(60)  # CLAIM -> LEASE -> apply
    d = cprobe(C, "chest", cx, cy, cz)
    if chest_slots_nonempty(d) == 0:
        raise Fail("fortress chest lost across the handoff: %s" % (d,))


def sc_container_handoff(run, A, B):
    """The lease holder quits mid-transfer: its RELEASE uploads the last
    contents, the server re-grants ownership to the surviving client,
    and the new holder's LEASE snapshot resumes the hopper transfer and
    the furnace burn with nothing lost or duplicated."""
    gy = settle(run, A, B)
    hx, hz = 135, 10
    owner, visitor = owner_of(run, A, B, hx, gy, hz)
    hy = gy
    top, mid, bot = (hx, hy + 2, hz), (hx, hy + 1, hz), (hx, hy, hz)
    owner.cmd("setblock %d %d %d CHEST" % bot)
    owner.cmd("setblock %d %d %d HOPPER 5" % mid)
    owner.cmd("setblock %d %d %d CHEST" % top)
    wait_block(run, owner, *mid, "HOPPER")
    owner.cmd("cset chest %d %d %d 0 STICK 4" % top)
    fx, fy, fz = hx + 2, hy, hz
    owner.cmd("setblock %d %d %d FURNACE" % (fx, fy, fz))
    wait_block(run, owner, fx, fy, fz, "FURNACE")
    owner.cmd("cset furnace %d %d %d 0 RAW_IRON 1" % (fx, fy, fz))
    owner.cmd("cset furnace %d %d %d 1 COAL 1" % (fx, fy, fz))
    wait_block(run, owner, fx, fy, fz, "LIT_FURNACE", timeout=90)
    # A second chain with an EMPTY hopper (never written, never uploaded
    # — no store entry exists for it anywhere) beside an empty top chest.
    hx2, hz2 = hx + 4, hz
    top2, mid2, bot2 = (hx2, hy + 2, hz2), (hx2, hy + 1, hz2), (hx2, hy, hz2)
    owner.cmd("setblock %d %d %d CHEST" % bot2)
    owner.cmd("setblock %d %d %d HOPPER 5" % mid2)
    owner.cmd("setblock %d %d %d CHEST" % top2)
    wait_block(run, owner, *mid2, "HOPPER")
    # Let a couple of items move, then the holder vanishes mid-transfer.
    run.sleep_ticks(40)
    owner.quit()
    # The survivor becomes owner, CLAIM -> LEASE, and the chain resumes.
    visitor.cmd("copen chest %d %d %d" % bot)
    wait_cslot(run, visitor, "chest", bot, 0, "STICK", 4,
               desc="handoff: bottom chest gets all sticks", timeout=200)
    wait_cslot(run, visitor, "chest", top, 0, None, desc="handoff: top drained")
    wait_block(run, visitor, fx, fy, fz, "LIT_FURNACE", timeout=90)
    # The empty hopper's local entry survived the LEASE apply (absent from
    # the snapshot = empty server-side, not gone): feed the second chain
    # and it flows under the new owner.
    visitor.cmd("copen chest %d %d %d" % bot2)
    visitor.cmd("cset chest %d %d %d 0 STICK 3" % top2)
    wait_cslot(run, visitor, "chest", bot2, 0, "STICK", 3,
               desc="handoff: kept empty-hopper entry transfers", timeout=200)


def sc_visitor_cas_reject(run, A, B):
    """Two visitors CAS-collide on one slot of an owned chest: exactly one
    CAS wins, the loser is rejected and rolls back by conservation (the
    deposited item returns to its pockets), and every client's view of
    the chest converges on the winner. A live hopper chain runs beside it
    so holder-side churn is happening while the CASes land."""
    gy = settle(run, A, B)
    hx, hz = 135, 10
    owner, _ = owner_of(run, A, B, hx, gy, hz)
    hy = gy
    # Hopper chain: top chest -> hopper -> bottom chest, sticks flowing.
    top, mid, bot = (hx, hy + 2, hz), (hx, hy + 1, hz), (hx, hy, hz)
    owner.cmd("setblock %d %d %d CHEST" % bot)
    owner.cmd("setblock %d %d %d HOPPER 5" % mid)
    owner.cmd("setblock %d %d %d CHEST" % top)
    wait_block(run, owner, *mid, "HOPPER")
    owner.cmd("cset chest %d %d %d 0 STICK 10" % top)
    # The contended chest, owned by the same holder.
    vx, vz = hx + 3, hz
    owner.cmd("setblock %d %d %d CHEST" % (vx, hy, vz))
    wait_block(run, owner, vx, hy, vz, "CHEST")
    C = run.client("C", (260.0, 90.0, 10.0))
    D = run.client("D", (260.0, 90.0, 14.0))
    run.wait_ready(C)
    run.wait_ready(D)
    C.cmd("copen chest %d %d %d" % (vx, hy, vz))
    D.cmd("copen chest %d %d %d" % (vx, hy, vz))
    run.sleep_ticks(20)
    # Simultaneous optimistic writes to slot 0: both expected EMPTY, so
    # whichever CAS lands second must be rejected.
    C.cmd("cset chest %d %d %d 0 STONE 5" % (vx, hy, vz))
    D.cmd("cset chest %d %d %d 0 GOLD_BLOCK 2" % (vx, hy, vz))
    run.sleep_ticks(60)
    winner = cprobe(owner, "chest", vx, hy, vz)
    s0 = cslot(winner, 0)
    if s0 is None or s0["name"] not in ("STONE", "GOLD_BLOCK"):
        raise Fail("contended slot neither item: %s" % s0)
    win_name, lose_name, lose_n = ("STONE", "GOLD_BLOCK", 2) if s0["name"] == "STONE" \
        else ("GOLD_BLOCK", "STONE", 5)
    if s0["count"] != (5 if win_name == "STONE" else 2):
        raise Fail("winner count wrong: %s" % s0)
    # Both visitors' views converge on the winner (the loser's optimistic
    # write self-heals through the reject's CONTENTS re-fetch + relays).
    for c in (C, D):
        wait_cslot(run, c, "chest", (vx, hy, vz), 0, win_name, s0["count"],
                   desc="converged view", timeout=60)
    # Conservation: the loser's rejected deposit came back.
    loser = D if lose_name == "GOLD_BLOCK" else C
    run.wait("rejected deposit returned",
             lambda: inv_count(loser.dump.last_state(), lose_name) +
             item_count(loser.dump.last_state(), lose_name) >= lose_n, timeout=60)
    # And the running chain stayed conserved: every stick is inside the
    # three containers — none lost to the concurrent op traffic.
    wait_cslot(run, owner, "chest", top, 0, None, desc="top drained", timeout=200)
    run.sleep_ticks(20)
    tot = 0
    for pos in (top, mid, bot):
        kind = "hopper" if pos == mid else "chest"
        d = cprobe(owner, kind, *pos)
        if d:
            tot += sum(x["count"] for x in d.get("slots", []) if x["name"] == "STICK")
    if tot != 10:
        raise Fail("hopper chain lost items under CAS race: %d/10" % tot)


def sc_sign_text(run, A, B):
    """Sign front text: an editor commit on one client relays through the
    server to nearby viewers and to late joiners via the chunk-request
    sync; breaking the sign clears the record everywhere."""
    gy = settle(run, A, B)
    sx, sy, sz = 135, gy, 10  # chunk 2 — inside both clients' view radii

    A.cmd("setblock %d %d %d STONE" % (sx, sy - 1, sz))
    A.cmd("setblock %d %d %d STANDING_SIGN" % (sx, sy, sz))
    wait_block(run, A, sx, sy, sz, "STANDING_SIGN")
    wait_block(run, B, sx, sy, sz, "STANDING_SIGN")

    # A edits through the real open/type/commit path; the server accepts,
    # stores, and broadcasts — B applies the echo (no record until then).
    A.cmd("signedit %d %d %d HELLO WORLD|FROM CLIENT A" % (sx, sy, sz))
    wait_sign(run, A, (sx, sy, sz), "HELLO WORLD|FROM CLIENT A",
              desc="A committed text")
    wait_sign(run, B, (sx, sy, sz), "HELLO WORLD|FROM CLIENT A",
              desc="B sees the broadcast")

    # A late joiner gets the stored text with its chunk-request sync.
    C = run.client("C", (140.0, 90.0, 10.0))
    run.wait_ready(C)
    wait_block(run, C, sx, sy, sz, "STANDING_SIGN")
    wait_sign(run, C, (sx, sy, sz), "HELLO WORLD|FROM CLIENT A",
              desc="late joiner gets stored text")

    # Editing again overwrites on every client.
    B.cmd("signedit %d %d %d SECOND|EDIT|BY B" % (sx, sy, sz))
    wait_sign(run, A, (sx, sy, sz), "SECOND|EDIT|BY B", desc="A sees B's edit")

    # Breaking the sign clears the record on other clients too.
    A.cmd("setblock %d %d %d AIR" % (sx, sy, sz))
    wait_block(run, B, sx, sy, sz, "AIR")
    wait_sign(run, B, (sx, sy, sz), "", desc="break clears text")


def chat_evs(c, **want):
    """chat_received details on c whose fields exactly match."""
    out = []
    for e in c.dump.events:
        if e.get("name") != "chat_received":
            continue
        d = e.get("detail", {})
        if all(d.get(k) == v for k, v in want.items()):
            out.append(d)
    return out


def sc_chat(run, A, B):
    """Chat: /name sets + dedupes display names, player lines broadcast
    with the server-stamped sender, /msg whispers to the target with a
    sender echo, unknown targets error to the sender only, and joins,
    renames and quits land as system lines."""
    # Both initial PLAYER_NAME broadcasts (default names) land before we
    # rename — the join system lines are in the early events.
    run.wait("initial name table on A",
             lambda: len((A.dump.last_state() or {}).get("players", [])) >= 2, timeout=60)
    run.wait("A saw a join line", lambda: any(
        "joined the game" in (e.get("detail", {}).get("text") or "")
        for e in A.dump.events if e.get("name") == "chat_received"), timeout=30)

    A.cmd("chat /name Alice")
    B.cmd("chat /name Bob")
    run.wait("A sees rename to Alice", lambda: any(
        "Alice" in (e.get("detail", {}).get("text") or "")
        for e in A.dump.events if e.get("name") == "chat_received"), timeout=30)
    run.wait("B effective name is Bob",
             lambda: "Bob" in (B.dump.last_state() or {}).get("players", []), timeout=30)

    # A public line broadcasts to the peer and echoes back to the sender.
    A.cmd("chat hi bob")
    run.wait("B sees Alice's line",
             lambda: chat_evs(B, kind=0, **{"from": "Alice", "text": "hi bob"}), timeout=30)
    run.wait("A sees its own line",
             lambda: chat_evs(A, kind=0, **{"from": "Alice", "text": "hi bob"}), timeout=30)

    # A whisper reaches the target and echoes to the sender.
    A.cmd("chat /msg Bob psst")
    run.wait("B got the whisper",
             lambda: chat_evs(B, kind=2, **{"from": "Alice", "text": "psst"}), timeout=30)
    run.wait("A got the echo",
             lambda: chat_evs(A, kind=2, **{"from": "Alice", "text": "psst"}), timeout=30)

    # Unknown target: the private error goes to the sender only.
    n_b = len(B.dump.events)
    A.cmd("chat /msg Nobody x")
    run.wait("A got the no-player error", lambda: any(
        "No player named Nobody" in (e.get("detail", {}).get("text") or "")
        for e in A.dump.events if e.get("name") == "chat_received"), timeout=30)
    if any(e.get("name") == "chat_received" for e in B.dump.events[n_b:]):
        raise Fail("whisper to unknown target leaked to B")

    # A late joiner asking for a taken name (different case) is deduped.
    C = run.client("C", POS_C)
    run.wait_ready(C)
    C.cmd("chat /name alice")
    run.wait("C deduped to alice_2",
             lambda: "alice_2" in (C.dump.last_state() or {}).get("players", []), timeout=30)

    # Disconnecting broadcasts a "left the game" line to everyone else.
    C.quit()
    run.wait("A sees alice_2 leave", lambda: any(
        "left the game" in (e.get("detail", {}).get("text") or "")
        for e in A.dump.events if e.get("name") == "chat_received"), timeout=30)


def sc_weather(run, A, B):
    """Weather (protocol v30/v31): client A's ctl `weather` request goes through
    the server's WEATHER set handler and the authoritative broadcast snap
    lands on both clients (sender included)."""
    A.cmd("weather overcast 120")
    run.wait("A snapped to overcast",
             lambda: (A.dump.last_state() or {}).get("weather") == "overcast", timeout=30)
    run.wait("B snapped to overcast",
             lambda: (B.dump.last_state() or {}).get("weather") == "overcast", timeout=30)
    # v31: a second kind (cloudy) propagates the same way.
    A.cmd("weather cloudy 90")
    run.wait("A snapped to cloudy",
             lambda: (A.dump.last_state() or {}).get("weather") == "cloudy", timeout=30)
    run.wait("B snapped to cloudy",
             lambda: (B.dump.last_state() or {}).get("weather") == "cloudy", timeout=30)


def sc_disconnect_cleanup(run, A, B):
    gy = settle(run, A, B)
    A.cmd("drop DIRT 1 10.5 %d 10.5" % gy)
    A.goto(10.5, gy + 1.7, 16.5)
    run.wait("item on B", lambda: find_item(B.dump.last_state()) is not None, timeout=60)
    B.quit()
    run.sleep_ticks(60)
    if find_item(A.dump.last_state()) is None:
        raise Fail("item vanished on A after B quit")
    B2 = run.client("B2", POS_B)
    run.wait_ready(B2)
    run.wait("item back on reconnect", lambda: find_item(B2.dump.last_state()) is not None, timeout=120)


def avatar_mobs_of(st):
    """Remote-player avatars (uid != 0) — the inverse of mobs_of()."""
    return [m for m in (st.get("mobs", []) if st else []) if m.get("uid", 0) != 0]


def cmd_health(run, c, cmd, event_name, timeout=30):
    """Send a health command until its *_result event reports applied=1 —
    the shared i-frame window (72 ticks) can refuse a `damage` that lands
    too soon after the previous hit, so retry with a >0.5s gap."""
    deadline = time.time() + timeout
    n0 = len(c.dump.events)
    while time.time() < deadline:
        c.cmd(cmd)
        time.sleep(0.7)
        c.dump.poll()
        hits = [e for e in c.dump.events[n0:]
                if e.get("name") == event_name and e.get("detail", {}).get("applied") == 1]
        if hits:
            return hits[-1]["detail"]
    raise Fail("%s never applied on %s" % (cmd, c.name))


def sc_health(run, A, B):
    """Player health: the shared damage funnel, instant food healing,
    fire at the feet cell, death + respawn, and the remote avatar hurt
    flash a health drop triggers on the peer."""
    gy = settle(run, A, B)
    A.cmd("mode survival")
    A.cmd("peaceful off")  # deterministic health — no regen (no mobs spawned)
    run.wait("A at full health",
             lambda: (A.dump.last_state() or {}).get("health") == 20.0, timeout=30)

    # Shared damage funnel (survival only — gated by i-frames).
    cmd_health(run, A, "damage 6", "damage_result")
    run.wait("A damaged", lambda: (A.dump.last_state() or {}).get("health") == 14.0, timeout=30)

    # The drop rides the player-location payload: B's avatar for A flashes.
    # The flash lives ~0.3s, so scan the state history — the check starts
    # after the applied-wait, by which time the window may have passed.
    run.wait("B saw avatar hurt flash",
             lambda: any(m.get("hurt_ticks", 0) > 0
                         for st in B.dump.states for m in avatar_mobs_of(st)),
             timeout=60)

    # Instant eat (beta-style): apple heals 4 half-hearts, one is consumed.
    A.cmd("give APPLE 4")
    run.wait("apples held", lambda: inv_count(A.dump.last_state(), "APPLE") >= 4, timeout=30)
    A.cmd("eat")
    run.wait("eat applied", lambda: any(
        e.get("name") == "eat_result" and e.get("detail", {}).get("applied") == 1
        for e in A.dump.events), timeout=30)
    run.wait("eat healed + consumed",
             lambda: (A.dump.last_state() or {}).get("health") == 18.0 and
                     inv_count(A.dump.last_state(), "APPLE") == 3, timeout=30)

    # Environmental damage: fire in the feet cell burns per i-frame window.
    A.cmd("setblock 10 %d 10 FIRE" % gy)
    run.wait("fire burns A",
             lambda: 0.0 < (A.dump.last_state() or {}).get("health", 20.0) < 18.0, timeout=60)
    A.cmd("setblock 10 %d 10 AIR" % gy)

    # Death: health pins at 0, dead raises the (locked) death screen.
    cmd_health(run, A, "damage 40", "damage_result")
    run.wait("A dead", lambda: (A.dump.last_state() or {}).get("dead") == 1 and
             (A.dump.last_state() or {}).get("health") == 0.0, timeout=30)

    # Respawn clears the death state with full vitals. (The REPGAME_FLY pin
    # re-asserts the camera every tick, so the spawn teleport itself isn't
    # observable here — rep_tests covers repgame_respawn's position reset.)
    A.cmd("respawn")
    run.wait("respawn applied", lambda: A.dump.has_event("respawn_result"), timeout=30)
    run.wait("A alive again", lambda: (A.dump.last_state() or {}).get("health") == 20.0 and
             (A.dump.last_state() or {}).get("dead") == 0, timeout=30)


def sc_armor(run, A, B):
    """Equipped armor: A's pieces ride the player-location payload and B's
    avatar for A reports the same gear; unequipping propagates back too."""
    settle(run, A, B)
    A.cmd("armor head DIAMOND_HELMET")
    A.cmd("armor chest IRON_CHESTPLATE")
    A.cmd("armor legs GOLD_LEGGINGS")
    A.cmd("armor feet DIAMOND_BOOTS")
    run.wait("A equipped",
             lambda: (A.dump.last_state() or {}).get("armor") ==
             ["DIAMOND_HELMET", "IRON_CHESTPLATE", "GOLD_LEGGINGS", "DIAMOND_BOOTS"],
             timeout=30)
    # The gear rides NetPlayerPayload::armor — B's avatar for A carries it.
    run.wait("B sees A's armor", lambda: any(
        m.get("armor") == ["DIAMOND_HELMET", "IRON_CHESTPLATE", "GOLD_LEGGINGS", "DIAMOND_BOOTS"]
        for m in avatar_mobs_of(B.dump.last_state())), timeout=60)
    # Unequipping one slot propagates through the same path.
    A.cmd("armor feet none")
    run.wait("A boots off",
             lambda: (A.dump.last_state() or {}).get("armor") ==
             ["DIAMOND_HELMET", "IRON_CHESTPLATE", "GOLD_LEGGINGS", ""],
             timeout=30)
    run.wait("B sees boots off", lambda: any(
        m.get("armor") == ["DIAMOND_HELMET", "IRON_CHESTPLATE", "GOLD_LEGGINGS", ""]
        for m in avatar_mobs_of(B.dump.last_state())), timeout=60)


def sc_avatar_swing(run, A, B):
    """Arm swing: A pinning the left button (mine/attack hold) sends
    NET_PLAYER_FLAG_SWINGING; B's avatar for A latches it and runs the
    HeldSwing chop phase until release."""
    settle(run, A, B)
    A.cmd("swing on")
    run.wait("B sees A swinging", lambda: any(
        m.get("swinging", 0) == 1 for m in avatar_mobs_of(B.dump.last_state())), timeout=60)
    run.wait("B avatar chop phase advances", lambda: any(
        m.get("swing_phase", 0.0) > 0.0 for m in avatar_mobs_of(B.dump.last_state())), timeout=60)
    A.cmd("swing off")
    run.wait("B sees A stop", lambda: all(
        m.get("swinging", 0) == 0 for m in avatar_mobs_of(B.dump.last_state())), timeout=60)


def sc_dimension(run, A, B):
    """Cross-dimension isolation: a player in the nether band vanishes from
    an overworld peer's avatar list, but the streamed position still backs
    /tp <player>; once the peer follows, the avatars are visible again."""
    settle(run, A, B)

    def avatars(c):
        return avatar_mobs_of(c.dump.last_state())

    def pos_y(c):
        return (c.dump.last_state() or {}).get("pos", [0, 0, 0])[1]

    # Give each client a distinct server-side name — both request "Player"
    # and the dump's "name" is the requested (not deduped) spelling, so
    # /tp by that name can resolve to the wrong fd.
    A.cmd("chat /name DimA")
    B.cmd("chat /name DimB")
    run.wait("names propagated",
             lambda: "DimA" in ((B.dump.last_state() or {}).get("players") or []) and
                     "DimB" in ((A.dump.last_state() or {}).get("players") or []),
             timeout=60)

    # Baseline: overworld peers see each other's avatars, and /tp works.
    run.wait("avatars visible in overworld",
             lambda: len(avatars(A)) >= 1 and len(avatars(B)) >= 1, timeout=120)
    B.cmd("chat /tp DimA")
    run.wait("baseline /tp moves B", lambda: dist(
        (B.dump.last_state() or {}).get("pos", [0, 0, 0]), A.pos) < 5, timeout=60)

    # A travels to the nether through the /nether portal path.
    A.cmd("chat /nether")
    run.wait("A in nether band", lambda: pos_y(A) < -2000, timeout=60)

    # B's dimension filter removes A's avatar, while the streamed position
    # still resolves /tp <player> into the nether band.
    run.wait("B lost A's avatar", lambda: len(avatars(B)) == 0, timeout=60)
    B.cmd("chat /tp DimA")
    run.wait("B followed via /tp", lambda: pos_y(B) < -2000, timeout=60)

    # Both in the nether band: avatars visible again. A is pinned static so
    # its position dedupe has nothing new to broadcast — nudge it a couple
    # blocks (real play moves constantly) so B gets a same-dimension packet
    # and respawns the avatar.
    ax, ay, az = (A.dump.last_state() or {}).get("pos", A.pos)
    A.goto(ax + 2, ay, az)
    run.wait("avatars back in nether",
             lambda: len(avatars(A)) >= 1 and len(avatars(B)) >= 1, timeout=120)

    # A returns; B (still in the nether) loses the avatar once more.
    A.cmd("chat /overworld")
    run.wait("A back in overworld", lambda: pos_y(A) > -2000, timeout=60)
    run.wait("B lost A's avatar again", lambda: len(avatars(B)) == 0, timeout=60)


def sc_nether_spawner(run, A, B):
    """Nether near-player spawner over MP: despawnable hostiles appear next
    to a real player and KEEP appearing after the player relocates.
    Regression for the field report of ~8 spawns, then 0 forever after
    moving (spawner pins covered here are the own-chunk gate and the
    negative-y floor scan)."""
    # A real (unpinned) client: REPGAME_FLY would disable the spawner via
    # RepGame::fly_mode(). /fly keeps it airborne after teleports.
    N = run.client("N", POS_A, fly=False)
    run.wait_ready(N)
    N.cmd("chat /fly on")
    N.cmd("chat /nether")
    run.wait("N in nether band",
             lambda: (N.dump.last_state() or {}).get("pos", [0, 0, 0])[1] < -2000,
             timeout=180)
    # A sealed arena at the landing spot too — mapgen can put a lava ocean
    # under it, and a pad alone is lit/flooded by that lava.
    run.wait("roles cover the landing spot",
             lambda: (N.dump.last_state() or {}).get("roles", {}).get("owner", 0) > 0,
             timeout=180)
    p0 = (N.dump.last_state() or {})["pos"]
    _nether_spawn_arena(run, N, *p0)

    def despawnables(c):
        return [m for m in mobs_of(c.dump.last_state()) if m.get("despawnable")]

    # First site: piglins/withers must show up near the player.
    run.wait("nether hostiles appear", lambda: len(despawnables(N)) > 0, timeout=300)
    p1 = (N.dump.last_state() or {})["pos"]

    # The user killed a couple before the drought — exercise the remove path.
    victim = despawnables(N)[0]
    N.cmd("hit %s" % victim["net_id"])
    run.wait("killed mob removed",
             lambda: all(m["net_id"] != victim["net_id"] for m in mobs_of(N.dump.last_state())),
             timeout=240)

    # Relocate ~250 blocks east at the same height and build the same sealed
    # arena 24-47 blocks out so every scan column has a whitelisted floor
    # regardless of how deep the local cavern runs.
    nx, ny, nz = p1[0] + 250.0, p1[1], p1[2]
    N.goto(nx, ny, nz)
    run.wait("N relocated",
             lambda: dist((N.dump.last_state() or {}).get("pos", [0, 0, 0]), (nx, ny, nz)) < 3,
             timeout=60)
    run.wait("roles cover the new spot",
             lambda: (N.dump.last_state() or {}).get("roles", {}).get("owner", 0) > 0,
             timeout=180)
    _nether_spawn_arena(run, N, nx, ny, nz)
    # The old site's despawnables must be gone (distance/role-revoke drop).
    run.wait("old hostiles gone", lambda: len(despawnables(N)) == 0, timeout=240)
    # And the spawner must repopulate at the new spot.
    run.wait("hostiles after move", lambda: len(despawnables(N)) > 0, timeout=300)


def sc_avatar_at_mob_cap(run, A, B):
    """A full mob list must not drop a late joiner's avatar (MAX_MOBS gates
    locally created mobs, not storage)."""
    gy = settle(run, A, B)
    x, z = int(A.pos[0]), int(A.pos[2])
    for i in range(270):
        A.cmd("mob pig %d %d %d" % (x + (i % 20) - 10, gy, z + (i // 20) - 7))
    run.wait("A at mob cap",
             lambda: len((A.dump.last_state() or {}).get("mobs", [])) >= 256, timeout=120, period=0.2)
    # Late joiner near A's pad (inside the shared view band).
    C = run.client("C", (30.0, 90.0, 10.0))
    run.wait_ready(C)
    run.sleep_ticks(60)

    def avatar_near(c, pos, tol=15.0):
        return any(dist(m["pos"], pos) < tol for m in avatar_mobs_of(c.dump.last_state()))

    run.wait("A sees C's avatar", lambda: avatar_near(A, C.pos), timeout=60)
    run.wait("C sees A's avatar", lambda: avatar_near(C, A.pos), timeout=60)


def _role_now(c, cx, cy, cz, timeout=10):
    """Send one `role` command and return the role int it reports
    (NET_ROLE_NONE=0 / VIEWER=1 / OWNER=2), or None on timeout."""
    n0 = len(c.dump.events)
    c.cmd("role %d %d %d" % (cx, cy, cz))
    deadline = time.time() + timeout
    while time.time() < deadline:
        c.dump.poll()
        hits = [e for e in c.dump.events[n0:]
                if e.get("name") == "role" and e.get("detail", {}).get("chunk") == [cx, cy, cz]]
        if hits:
            return hits[-1]["detail"]["role"]
        time.sleep(0.1)
    return None


def _clock_power_samples(run, c, x, y, z, samples=10, gap=0.3):
    """Probe a cell's redstone power over a window; an oscillator yields
    >=2 distinct values, a frozen circuit stays at one."""
    seen = set()
    for _ in range(samples):
        d = wait_probe(run, c, x, y, z, timeout=15)
        seen.add(d.get("power"))
        time.sleep(gap)
    return seen


def sc_redstone_clock_rejoin(run, A, B):
    """Frozen-clock revival in multiplayer (docs/redstone.md): a torch
    oscillator must restart when its simulating owner disconnects and the
    server re-elects a new owner, and again when a fresh client joins
    after everyone left."""
    gy = settle(run, A, B)
    # Torch inverter on A's pad — test_redstone_revival's geometry:
    # T attached to STONE_B's -x face (rotation 6) hard-powers STONE_A
    # above; D2 reads it and weakly powers STONE_B, switching T off.
    A.cmd("setblock 11 %d 10 STONE" % gy)          # STONE_B: torch attachment
    A.cmd("setblock 10 %d 10 STONE" % (gy + 1))    # STONE_A: above the torch
    run.sleep_ticks(20)
    A.cmd("setblock 10 %d 10 REDSTONE_TORCH 6" % gy)
    A.cmd("setblock 11 %d 10 REDSTONE_WIRE_CROSS_UNPOWERED" % (gy + 1))
    torch_x, torch_y, torch_z = 10, gy, 10
    chunk = [torch_x // 62, torch_y // 62, torch_z // 62]

    seen = _clock_power_samples(run, A, torch_x, torch_y, torch_z)
    if len(seen) < 2:
        raise Fail("clock never oscillated on A (powers %s)" % sorted(seen))

    # Phase 1: B moves onto A's pad so the clock chunk is covered by its
    # view, then A quits — the server re-elects B and B's role-grant gate
    # scan restarts the frozen circuit.
    B.goto(10.5, gy + 1.7, 14.5)
    run.sleep_ticks(60)
    A.quit()
    run.wait("B owns the clock chunk",
             lambda: _role_now(B, *chunk) == 2, timeout=120)
    seen = _clock_power_samples(run, B, torch_x, torch_y, torch_z)
    if len(seen) < 2:
        raise Fail("clock stayed dead on B after A left (powers %s)" % sorted(seen))

    # Phase 2: everyone leaves, then a fresh client joins — the chunk's
    # finalize scan + owner grant restart the clock again.
    B.quit()
    run.sleep_ticks(60)
    C = run.client("C", POS_A)
    run.wait_ready(C)
    run.wait("C owns the clock chunk",
             lambda: _role_now(C, *chunk) == 2, timeout=120)
    seen = _clock_power_samples(run, C, torch_x, torch_y, torch_z, samples=14)
    if len(seen) < 2:
        raise Fail("clock stayed dead on fresh client C (powers %s)" % sorted(seen))


def _sim(c):
    """The client's last-state sim counters (mp_test.hpp `sim` field)."""
    return (c.dump.last_state() or {}).get("sim") or {}


def _probe_or(run, c, x, y, z):
    """wait_probe that tolerates a missing probe reply so it can sit inside
    a run.wait predicate (wait_probe raises Fail on timeout)."""
    try:
        return wait_probe(run, c, x, y, z, timeout=10)
    except Fail:
        return {}


def sc_owner_sim_foreign_edit(run, A, B):
    """A non-owner's edit applies (intent) but its side effects run on the
    owner: B builds a powered dust line + lamp inside A's chunk; the lamp
    lights via A's settle, and B's drain drops the foreign wakes it
    scheduled from its own writes and A's relays."""
    gy = settle(run, A, B)
    chunk = [0, gy // 62, 0]
    if _role_now(A, *chunk) != 2:
        raise Fail("A is not OWNER of its pad chunk")
    if _role_now(B, *chunk) == 2:
        raise Fail("B unexpectedly owns A's pad chunk")

    def setb(who, x, y, z, name):
        who.cmd("setblock %d %d %d %s" % (x, y, z, name))

    # Dust line x=9..13 powered by a source at x=8, lamp beside the source
    # — all inside chunk 0. (A lamp at the line end gets nothing: dust
    # only powers cells its display shape points into.) x=13 hangs off
    # the 5x5 pad, so extend the floor under it first.
    setb(B, 13, PLATFORM_Y, 10, "STONE")
    run.sleep_ticks(5)
    for x in range(9, 14):
        setb(B, x, gy, 10, "REDSTONE_WIRE_CROSS_UNPOWERED")
    setb(B, 8, gy, 9, "REDSTONE_LAMP")
    run.sleep_ticks(20)
    setb(B, 8, gy, 10, "REDSTONE_BLOCK")

    run.wait("line end powered on A (owner)", lambda: _probe_or(run, A, 13, gy, 10).get("power", 0) > 0, timeout=60)
    run.wait("line end powered on B (editor)", lambda: _probe_or(run, B, 13, gy, 10).get("power", 0) > 0, timeout=60)
    run.wait("lamp lit on A", lambda: _probe_or(run, A, 8, gy, 9).get("power", 0) > 0, timeout=60)
    run.wait("lamp lit on B", lambda: _probe_or(run, B, 8, gy, 9).get("power", 0) > 0, timeout=60)
    run.wait("B dropped foreign sim events", lambda: _sim(B).get("dropped", 0) > 0, timeout=60)
    run.wait("A ran sim events", lambda: _sim(A).get("run", 0) > 0, timeout=30)
    power_a = wait_probe(run, A, 12, gy, 10, timeout=10).get("power")
    power_b = wait_probe(run, B, 12, gy, 10, timeout=10).get("power")
    if power_a != power_b:
        raise Fail("dust power diverged: A=%s B=%s" % (power_a, power_b))

    # Removing the source must go dark on both clients the same way.
    setb(B, 8, gy, 10, "AIR")
    run.wait("line dark on A", lambda: _probe_or(run, A, 13, gy, 10).get("power") == 0, timeout=60)
    run.wait("line dark on B", lambda: _probe_or(run, B, 13, gy, 10).get("power") == 0, timeout=60)


def sc_owner_sim_cross_border(run, A, B):
    """A circuit straddling a chunk boundary propagates purely through
    relayed writes: the +2-chunk incumbent hysteresis leaves exactly one
    A-owned|B-owned boundary between the two pads — found by probing
    roles, like sc_boundary_rest. A powered dust line across it lights
    its far end in B's chunk, and a torch inverter whose cells live in
    both chunks keeps oscillating."""
    gy = settle(run, A, B)
    cy = gy // 62
    # The +2-chunk incumbent hysteresis means the A|B split isn't at a
    # fixed chunk — probe the actual roles and find the boundary: a chunk
    # A owns whose +x neighbour is owned by B (same as sc_boundary_rest).
    roles = {cx: (_role_now(A, cx, cy, 0), _role_now(B, cx, cy, 0)) for cx in range(-1, 7)}
    bc = None
    for cx in range(-1, 6):
        if roles[cx][0] == 2 and roles[cx + 1][0] != 2 and roles[cx + 1][1] == 2:
            bc = cx
    if bc is None:
        raise Fail("no A-owned|B-owned chunk boundary found, roles=%s" % (roles,))
    bx = 62 * (bc + 1)  # first x of the B-owned chunk

    # Floor row across the boundary so the circuit sits on stone.
    for x in range(bx - 8, bx + 12):
        A.cmd("setblock %d %d 10 STONE" % (x, PLATFORM_Y))
    run.sleep_ticks(20)
    # Powered line crossing the boundary into B's chunk.
    for x in range(bx - 4, bx + 4):
        A.cmd("setblock %d %d 10 REDSTONE_WIRE_CROSS_UNPOWERED" % (x, gy))
    run.sleep_ticks(10)
    A.cmd("setblock %d %d 10 REDSTONE_BLOCK" % (bx - 5, gy))

    run.wait("border line end powered on B (far owner)",
             lambda: _probe_or(run, B, bx + 3, gy, 10).get("power", 0) > 0, timeout=90)
    run.wait("border line end powered on A",
             lambda: _probe_or(run, A, bx + 3, gy, 10).get("power", 0) > 0, timeout=60)

    # Torch inverter straddling the boundary: torch + hard-powered stone in
    # A's chunk (x=bx-1), attachment stone + dust in B's chunk (x=bx).
    A.cmd("setblock %d %d 10 STONE" % (bx, gy + 3))       # STONE_B: attachment
    A.cmd("setblock %d %d 10 STONE" % (bx - 1, gy + 4))   # STONE_A: above torch
    run.sleep_ticks(10)
    A.cmd("setblock %d %d 10 REDSTONE_TORCH 6" % (bx - 1, gy + 3))
    A.cmd("setblock %d %d 10 REDSTONE_WIRE_CROSS_UNPOWERED" % (bx, gy + 4))
    tx, ty, tz = bx - 1, gy + 3, 10
    seen_a = _clock_power_samples(run, A, tx, ty, tz, samples=12)
    if len(seen_a) < 2:
        raise Fail("border clock never oscillated on A (powers %s)" % sorted(seen_a))
    seen_b = _clock_power_samples(run, B, tx, ty, tz, samples=12)
    if len(seen_b) < 2:
        raise Fail("border clock never oscillated on B (powers %s)" % sorted(seen_b))


def sc_owner_sim_fluid(run, A, B):
    """A non-owner's water pour still flows: B setblocks WATER in A's
    chunk; the owner runs the fluid sim and both clients see the spread."""
    gy = settle(run, A, B)
    chunk = [0, gy // 62, 0]
    if _role_now(A, *chunk) != 2:
        raise Fail("A is not OWNER of its pad chunk")
    if _role_now(B, *chunk) == 2:
        raise Fail("B unexpectedly owns A's pad chunk")

    B.cmd("setblock 10 %d 10 WATER" % gy)
    for who, tag in ((A, "owner"), (B, "editor")):
        run.wait("water spread on %s" % tag,
                 lambda c=who: _probe_or(run, c, 11, gy, 10).get("name") == "WATER",
                 timeout=90)
    run.wait("B dropped foreign sim events", lambda: _sim(B).get("dropped", 0) > 0, timeout=60)


def _named_events(c, name):
    return [e for e in c.dump.events if e.get("name") == name]


def _timers_n(events, chunk):
    for e in events:
        if e.get("detail", {}).get("chunk") == chunk and e["detail"].get("n", 0) > 0:
            return e["detail"]["n"]
    return 0


def sc_timer_handoff_flip(run, A, B):
    """Ownership flip with a timer in flight: A presses a stone button,
    ownership of A's pad chunk moves to B (both stay connected), and the
    pending release must arrive on B via TIMER_HANDOFF and fire there."""
    gy = settle(run, A, B)
    chunk = [0, gy // 62, 0]
    if _role_now(A, *chunk) != 2:
        raise Fail("A is not OWNER of its pad chunk")

    # rot-0 buttons mount on the -z face: stone at z-1, button beside it.
    A.cmd("setblock 10 %d 9 STONE" % gy)
    run.sleep_ticks(10)
    A.cmd("setblock 10 %d 10 STONE_BUTTON 0" % gy)
    run.sleep_ticks(10)
    A.cmd("press 10 %d 10" % gy)
    run.wait("button pressed on A",
             lambda: _probe_or(run, A, 10, gy, 10).get("power") == 15, timeout=30)

    # Flip ownership: B onto the pad, A a few chunks away (still viewing).
    # Re-press in a loop until the revoke lands — a release must be in
    # flight at the moment A's role drops (stone release = 20 gt ~ 1 s).
    B.goto(10.5, gy + 1.7, 14.5)
    A.goto(200.5, gy + 1.7, 10.5)
    deadline = time.time() + 120
    while _role_now(B, *chunk) != 2:
        if time.time() > deadline:
            raise Fail("B never took ownership of the pad chunk")
        A.cmd("press 10 %d 10" % gy)
        time.sleep(0.3)
    run.wait("A lost ownership", lambda: _role_now(A, *chunk) != 2, timeout=30)

    run.wait("A sent the timers",
             lambda: _timers_n(_named_events(A, "timers_sent"), chunk) > 0, timeout=30)
    run.wait("B received the timers",
             lambda: _timers_n(_named_events(B, "timers_received"), chunk) > 0, timeout=60)
    via = [e["detail"].get("via") for e in _named_events(B, "timers_received")
           if e.get("detail", {}).get("chunk") == chunk]
    if via and via[-1] not in ("grant", "handoff"):
        raise Fail("unexpected timers_received via=%s" % via)

    # The restored release event must fire on B: pressed -> released.
    run.wait("button released on B",
             lambda: _probe_or(run, B, 10, gy, 10).get("power") == 0, timeout=30)
    # And A agrees (relayed write).
    run.wait("button released on A",
             lambda: _probe_or(run, A, 10, gy, 10).get("power") == 0, timeout=30)


def sc_timer_button_logout_restart(run, A, B):
    """A pressed button's pending release survives the last logout AND a
    server restart: A presses and quits inside the release window; the
    server stores the handoff into world.db; a fresh client's OWNER grant
    restores it and the button releases."""
    # B must never view A's chunk — it plays no part here.
    B.quit()
    gy = platform(run, A, 10, 10)
    A.goto(10.5, gy + 1.7, 10.5)
    chunk = [0, gy // 62, 0]
    run.wait("A owns the pad chunk", lambda: _role_now(A, *chunk) == 2, timeout=120)

    A.cmd("setblock 10 %d 9 STONE" % gy)
    run.sleep_ticks(10)
    A.cmd("setblock 10 %d 10 STONE_BUTTON 0" % gy)
    run.sleep_ticks(10)
    # Press and quit inside the stone-button 1 s release window — no wait
    # for the press to confirm: the ctl runs the write on the next tick and
    # the shutdown handoff ships the queued release to the server, where
    # the last-viewer departure persists it.
    A.cmd("press 10 %d 10" % gy)
    run.sleep_ticks(8)
    A.quit()
    run.wait("handoff in server log",
             lambda: "timer handoff received" in run.server_log_tail(200), timeout=30)
    run.wait("timers persisted in server log",
             lambda: "timers persisted" in run.server_log_tail(200), timeout=60)

    run.restart_server()
    C = run.client("C", POS_A)
    run.wait_ready(C)
    run.wait("C owns the pad chunk", lambda: _role_now(C, *chunk) == 2, timeout=120)
    run.wait("C received the timers via grant",
             lambda: _timers_n(_named_events(C, "timers_received"), chunk) > 0, timeout=60)
    run.wait("button released on C",
             lambda: _probe_or(run, C, 10, gy, 10).get("power") == 0, timeout=60)


def sc_timer_crash_fallback(run, A, B):
    """A SIGKILLed owner can't hand off: the revival confirm-window path is
    the fallback that restarts the frozen clock on the next owner."""
    gy = settle(run, A, B)
    A.cmd("setblock 11 %d 10 STONE" % gy)
    A.cmd("setblock 10 %d 10 STONE" % (gy + 1))
    run.sleep_ticks(20)
    A.cmd("setblock 10 %d 10 REDSTONE_TORCH 6" % gy)
    A.cmd("setblock 11 %d 10 REDSTONE_WIRE_CROSS_UNPOWERED" % (gy + 1))
    torch = (10, gy, 10)
    chunk = [torch[0] // 62, torch[1] // 62, torch[2] // 62]

    seen = _clock_power_samples(run, A, *torch)
    if len(seen) < 2:
        raise Fail("clock never oscillated on A (powers %s)" % sorted(seen))

    # B is a live viewer of the clock chunk; kill A outright (SIGKILL —
    # no shutdown handoff can run).
    B.goto(10.5, gy + 1.7, 14.5)
    run.sleep_ticks(60)
    A.proc.kill()
    A.proc.wait(timeout=10)
    run.wait("B owns the clock chunk",
             lambda: _role_now(B, *chunk) == 2, timeout=120)
    if _timers_n(_named_events(A, "timers_sent"), chunk) != 0:
        raise Fail("crashed A somehow emitted timers_sent")
    seen = _clock_power_samples(run, B, *torch)
    if len(seen) < 2:
        raise Fail("clock stayed dead on B after A crashed (powers %s)" % sorted(seen))


# --- flying-machine persistence (sc_flying_machine_persist) -----------------

# The 6-block slimestone engine from test_flying_machine, relative to the
# rot-3 sticky piston's cell: SP3 (0,0,0); SLIME (0,0,1)+(1,0,0); SP1
# (1,0,1); OBSERVER rot5 (0,1,1)+(1,1,0). It leapfrogs +x.
FM_EXPECT = [
    ((0, 0, 0), "STICKY_PISTON", 3),
    ((0, 0, 1), "SLIME", 0),
    ((1, 0, 0), "SLIME", 0),
    ((1, 0, 1), "STICKY_PISTON", 1),
    ((0, 1, 1), "OBSERVER", 5),
    ((1, 1, 0), "OBSERVER", 5),
]
FM_NAMES = {"SLIME", "STICKY_PISTON", "OBSERVER", "MOVING_PISTON",
            "STICKY_PISTON_ARM_COLLISION", "PISTON_ARM_COLLISION"}


def _boxprobe(c, x0, y0, z0, x1, y1, z1, timeout=10):
    """One boxprobe command; returns the newest matching detail or None."""
    base = len(c.dump.events)
    c.cmd("boxprobe %d %d %d %d %d %d" % (x0, y0, z0, x1, y1, z1))
    end = time.time() + timeout
    while time.time() < end:
        c.dump.poll()
        hits = [e for e in c.dump.events[base:]
                if e.get("name") == "boxprobe" and e.get("detail", {}).get("box") == [x0, y0, z0, x1, y1, z1]]
        if hits:
            return hits[-1]["detail"]
        time.sleep(0.05)
    return None


_BLOCK_NAMES = {}


def _fm_cells(detail):
    """boxprobe detail -> {pos: (name, rot, disp)}; also grows the id->name
    table used to resolve a MOVING_PISTON's carried display_id."""
    out = {}
    for cell in (detail or {}).get("cells", []):
        if cell.get("name") != "unloaded" and cell.get("id") is not None:
            _BLOCK_NAMES[cell["id"]] = cell["name"]
        out[tuple(cell["pos"])] = (cell["name"], cell.get("rot"), cell.get("disp"))
    return out


def _fm_locate(cells, z_lo, z_hi):
    """Machine cells (any of the interesting names) inside the z band."""
    return {p: v for p, v in cells.items()
            if v[0] in FM_NAMES and z_lo <= p[2] <= z_hi}


def _fm_verify(machine):
    """Check the machine cells form the intact, fully-landed engine.
    Returns (ok, anchor-or-None)."""
    for pos, (name, rot, _d) in machine.items():
        if name != "STICKY_PISTON" or rot != 3:
            continue
        ax, ay, az = pos
        good = True
        for (dx, dy, dz), n, r in FM_EXPECT:
            c = machine.get((ax + dx, ay + dy, az + dz))
            if c is None or c[0] != n or c[1] != r:
                good = False
                break
        if good and len(machine) == 6:
            return True, pos
    return False, None


def _fm_logical(machine):
    """Resolve each cell to its logical block: MOVING_PISTON -> its carried
    display_id's name via a name lookup table we keep minimal — the engine's
    ids are fixed, so map by the disp name through the cell's own entry."""
    counts = {}
    for pos, (name, rot, disp) in machine.items():
        logical = name
        if name == "MOVING_PISTON":
            logical = _BLOCK_NAMES.get(disp, "disp:%s" % disp)
        counts[logical] = counts.get(logical, 0) + 1
    return counts


def _fm_alive(machine):
    """In-flight health: resolving MOVING_PISTON to its carried block, the
    engine must still hold 2 slime + 2 sticky pistons + 2 observers, with no
    foreign blocks; landed/moving arm heads are legal extras transiently."""
    counts = _fm_logical(machine)
    core = {k: counts.get(k, 0) for k in ("SLIME", "STICKY_PISTON", "OBSERVER")}
    if core != {"SLIME": 2, "STICKY_PISTON": 2, "OBSERVER": 2}:
        return False, "core counts %s (cells %s)" % (core, machine)
    allowed = {"SLIME", "STICKY_PISTON", "OBSERVER", "MOVING_PISTON",
               "STICKY_PISTON_ARM_COLLISION", "PISTON_ARM_COLLISION"}
    bad = {p: v for p, v in machine.items() if v[0] not in allowed}
    if bad:
        return False, "foreign cells %s" % bad
    xs = [p[0] for p in machine]
    if xs and max(xs) - min(xs) > 6:
        return False, "machine smeared over x %d..%d" % (min(xs), max(xs))
    return True, None


def _fm_min_x(machine):
    xs = [p[0] for p in machine]
    return min(xs) if xs else None


def sc_flying_machine_persist(run, A, B):
    """The user's bug: a flying machine loses a block across a multiplayer
    quit/rejoin (or server restart). Part 1 flies it ~200+ blocks with no
    save/load across chunk borders and the A|B ownership split. Part 2 is a
    matrix of quit delays after launch (different phases of the 2-gt move
    cycle) plus server-restart and stalled-at-frontier variants; every cycle
    builds a fresh engine in its own z lane, quits every client, rejoins a
    fresh one near the last known position and scans the lane's box for the
    intact 6-block layout."""
    gy = settle(run, A, B)
    oy = gy + 20  # hovers: nothing adjacent for the slime to stick to

    def fm_build(who, ox, oy, oz):
        who.cmd("setblock %d %d %d STICKY_PISTON 3" % (ox, oy, oz))
        who.cmd("setblock %d %d %d SLIME" % (ox, oy, oz + 1))
        who.cmd("setblock %d %d %d SLIME" % (ox + 1, oy, oz))
        who.cmd("setblock %d %d %d STICKY_PISTON 1" % (ox + 1, oy, oz + 1))
        who.cmd("setblock %d %d %d OBSERVER 5" % (ox, oy + 1, oz + 1))
        who.cmd("setblock %d %d %d OBSERVER 5" % (ox + 1, oy + 1, oz))

    def fm_launch(who, ox, oy, oz):
        who.cmd("setblock %d %d %d STONE" % (ox, oy + 2, oz + 1))
        run.sleep_ticks(4)
        who.cmd("setblock %d %d %d AIR" % (ox, oy + 2, oz + 1))

    def scan(c, ox, oy, oz, reach):
        return _fm_cells(_boxprobe(c, ox - 4, oy - 1, oz - 3,
                                   ox + reach, oy + 3, oz + 3))

    results = []

    # --- Part 1: no save/load — long flight over chunk borders ---------------
    # B stays on its pad at x=260: the machine crosses the A|B ownership
    # boundary mid-flight while both clients stay connected.
    ox, oz = 14, 20
    fm_build(A, ox, oy, oz)
    run.sleep_ticks(6)
    fm_launch(A, ox, oy, oz)
    # Confirm it's actually flying before trusting the chase.
    fly0 = None
    for _ in range(6):
        run.sleep_ticks(15)
        m = _fm_locate(scan(A, ox, oy, oz, 60), oz - 3, oz + 3)
        if m:
            fly0 = _fm_min_x(m)
            break
    if fly0 is None:
        raise Fail("machine never existed after launch: %s" % (m,))
    # Chase the engine eastward until it crosses the ownership boundary or
    # stalls; the count must stay 6 at every poll.
    moved = 0
    last_x = fly0
    boundary_hit = False
    still = 0
    roles_seen = {}
    t_end = time.time() + 240
    while time.time() < t_end:
        m = _fm_locate(scan(A, last_x - 10, oy, oz, 160), oz - 3, oz + 3)
        if not m:
            run.sleep_ticks(20)
            continue
        x0 = _fm_min_x(m)
        x1 = max(p[0] for p in m)
        moved = max(moved, x0 - ox)
        alive, why = _fm_alive(m)
        if not alive:
            # One rescan in case the poll caught a half-applied relay.
            run.sleep_ticks(8)
            m = _fm_locate(scan(A, last_x - 10, oy, oz, 160), oz - 3, oz + 3)
            alive, why = _fm_alive(m)
            if not alive:
                raise Fail("machine broke mid-flight at x=%d: %s cells=%s" % (
                    x0, why, sorted("%s@%s" % (v, p) for p, v in m.items())))
        # Keep the loaded frontier ahead of the engine.
        if x0 > A.pos[0] + 150:
            A.goto(x0 + 60.0, oy + 6.0, float(oz))
        cy = oy // 62
        # Roles for the chunk the leading edge is entering.
        cx = (x1 + 1) // 62
        ra, rb = _role_now(A, cx, cy, 0, timeout=5), _role_now(B, cx, cy, 0, timeout=5)
        roles_seen.setdefault(cx, set()).add((ra, rb))
        if rb == 2:
            boundary_hit = True
        # The trailing piston's min_x legitimately pauses inside a leapfrog
        # cycle — only call it stalled after several static polls.
        if x0 - last_x < 1 and x0 > ox + 8:
            still += 1
            if still >= 4:
                m = _fm_locate(scan(A, last_x - 10, oy, oz, 160), oz - 3, oz + 3)
                results.append(("noflight_stall", "x=%d roles=%s cells=%s" % (
                    x0, roles_seen, sorted("%s@%s" % (v, p) for p, v in m.items()))))
                break
        else:
            still = 0
        last_x = x0
        if boundary_hit and x0 > ox + 130:
            break
        run.sleep_ticks(30)
    if moved < 62:
        print("  machine stalled before a border (moved %d, roles=%s)" % (moved, roles_seen), flush=True)
    else:
        results.append(("noflight", "moved %d, boundary_hit=%s roles=%s" % (moved, boundary_hit, roles_seen)))

    # --- Part 2a: viewer takeover — B already watches the machine when A ---
    # quits mid-move: the server re-elects B, whose OWNER-grant scan must
    # land the orphaned MOVING_PISTON cells (the move's piston_moves side
    # table died with A — B only ever had mirror movers).
    failures = []
    for i, (tag, v) in enumerate([("takeover_mid", dict(midmove=True)),
                                  ("takeover_d4", dict(delay=4))]):
        if i == 0:
            builder = A
        else:
            builder = run.client("T%d" % i, POS_A)
            run.wait_ready(builder)
            run.sleep_ticks(40)
        lane = 30 + i * 10
        ox2, oy2, oz2 = 14, oy, lane
        fm_build(builder, ox2, oy2, oz2)
        run.sleep_ticks(6)
        fm_launch(builder, ox2, oy2, oz2)
        B.goto(ox2 + 8.0, oy2 + 2.0, float(oz2))
        run.sleep_ticks(50)
        if v.get("midmove"):
            t0 = time.time() + 30
            while time.time() < t0:
                d = _boxprobe(builder, ox2 - 4, oy2 - 1, oz2 - 3, ox2 + 30, oy2 + 3, oz2 + 3, timeout=4)
                if any(c[0] == "MOVING_PISTON" for c in _fm_cells(d).values()):
                    break
        else:
            run.sleep_ticks(v["delay"])
        pre_a = _fm_locate(scan(builder, ox2, oy2, oz2, 60), oz2 - 3, oz2 + 3)
        pre_b = _fm_locate(scan(B, ox2, oy2, oz2, 60), oz2 - 3, oz2 + 3)
        if not pre_b:
            raise Fail("[%s] B never saw the machine" % tag)
        builder.quit()
        builder.stop()
        del run.clients[builder.name]
        # Ownership re-elect + grant scan on B, then flight resumes.
        run.sleep_ticks(150)
        post = _fm_locate(scan(B, ox2, oy2, oz2, 80), oz2 - 3, oz2 + 3)
        strict_ok, _ = _fm_verify(post)
        ok, why = _fm_alive(post)
        entry = dict(tag=tag, pre_a=sorted("%s@%s" % (v2, p) for p, v2 in pre_a.items()),
                     pre_b=sorted("%s@%s" % (v2, p) for p, v2 in pre_b.items()),
                     post=sorted("%s@%s" % (v2, p) for p, v2 in post.items()),
                     ok=ok, strict=strict_ok, why=why, sim=_sim(B))
        results.append((tag, entry))
        if not ok:
            failures.append((tag, pre_b, post))
            print("  [%s] BROKE(%s): post=%s" % (tag, why, entry["post"]), flush=True)

    # --- Part 2b: sole-owner quit/rejoin matrix ------------------------------
    # B leaves too; from here a single fresh client owns the machine lanes.
    B.quit()
    B.stop()
    del run.clients["B"]
    A = run.client("R0", POS_A)
    run.wait_ready(A)
    run.sleep_ticks(60)

    variants = [
        ("d0", dict(delay=0)),
        ("d1", dict(delay=1)),
        ("d2", dict(delay=2)),
        ("d3", dict(delay=3)),
        ("d5", dict(delay=5)),
        ("d8", dict(delay=8)),
        ("d13", dict(delay=13)),
        ("d21", dict(delay=21)),
        ("midmove", dict(midmove=True)),
        ("midmove_restart", dict(midmove=True, restart=True)),
        ("stalled", dict(stall=True)),
    ]
    for i, (tag, v) in enumerate(variants):
        lane = 50 + i * 10
        ox2, oy2, oz2 = 14, oy, lane
        fm_build(A, ox2, oy2, oz2)
        run.sleep_ticks(6)
        fm_launch(A, ox2, oy2, oz2)
        if v.get("stall"):
            # Leave it until the engine reaches the unloaded frontier and
            # stops moving, then quit — the "long flight then quit" case.
            still = 0
            prev = None
            for _ in range(40):
                run.sleep_ticks(30)
                m = _fm_locate(scan(A, ox2, oy2, oz2, 160), oz2 - 3, oz2 + 3)
                x0 = _fm_min_x(m)
                if x0 is not None and prev is not None and x0 - prev < 1:
                    still += 1
                    if still >= 2:
                        break
                else:
                    still = 0
                if x0 is not None:
                    prev = x0
        elif v.get("midmove"):
            # Poll until the engine is mid-slide, then quit immediately —
            # the 2-gt MOVING_PISTON window is short, so this is racy by
            # nature; the pre-quit scan records what was actually there.
            t0 = time.time() + 30
            while time.time() < t0:
                d = _boxprobe(A, ox2 - 4, oy2 - 1, oz2 - 3, ox2 + 30, oy2 + 3, oz2 + 3, timeout=4)
                m = _fm_locate(_fm_cells(d), oz2 - 3, oz2 + 3)
                if any(v[0] == "MOVING_PISTON" for v in m.values()):
                    break
        else:
            run.sleep_ticks(v["delay"])
        # Record exactly what the quitting client saw.
        pre = _fm_locate(scan(A, ox2, oy2, oz2, 60), oz2 - 3, oz2 + 3)
        A.quit()
        A.stop()
        del run.clients[A.name]
        run.sleep_ticks(15)
        if v.get("restart"):
            run.restart_server()
        # Fresh client lands near the engine's last known position.
        cx = (pre and _fm_min_x(pre) or ox2) + 20.0
        C = run.client("C%d" % i, (cx, oy2 + 2.0, float(oz2)))
        run.wait_ready(C)
        run.sleep_ticks(90)  # chunk finalize + role grant + rescue scan
        post = _fm_locate(scan(C, ox2, oy2, oz2, 80), oz2 - 3, oz2 + 3)
        # The engine may have resumed moving after rejoin, so the strict
        # landed-layout check is informational; a break is a lost/foreign
        # block (alive check resolves MOVING_PISTON via its carried id).
        strict_ok, _ = _fm_verify(post)
        ok, why = _fm_alive(post)
        sim = _sim(C)
        entry = dict(tag=tag, pre=sorted("%s@%s" % (v2, p) for p, v2 in pre.items()),
                     post=sorted("%s@%s" % (v2, p) for p, v2 in post.items()),
                     ok=ok, strict=strict_ok, why=why, sim=sim)
        results.append((tag, entry))
        if not ok:
            failures.append((tag, pre, post))
            print("  [%s] BROKE(%s): pre=%s post=%s" % (tag, why, entry["pre"], entry["post"]), flush=True)
        # A is gone; C becomes the next cycle's quitter... but a cleaner
        # read keeps one owner: quit C too and let the next cycle rejoin.
        # (Next cycle re-uses A only via a fresh client anyway.)
        A = C  # subsequent cycles quit this client

    # --- Part 3: chunk-border straddle (stale-diff clobber repro) -----------
    # The engine flies +x across the x=61|62 chunk border; a mid-flight
    # quit+rejoin races the fresh owner's resumed sim on chunk 1 against
    # chunk 0's CHUNK_DIFF_RESULT, whose halo copy of the x=62 border cell is
    # as-of diff-assembly time. After the rejoined client's probe, all
    # clients quit (server freezes) and a ground-truth client reads what the
    # server actually has — C-vs-D position mismatches expose clobbered cells.
    for i, (tag, v) in enumerate([("clob_d0", dict(delay=0)),
                                  ("clob_d2", dict(delay=2)),
                                  ("clob_d6", dict(delay=6))]):
        lane = 200 + i * 10
        ox2, oy2, oz2 = 58, oy, lane
        fm_build(A, ox2, oy2, oz2)
        run.sleep_ticks(6)
        fm_launch(A, ox2, oy2, oz2)
        # Fly until a machine cell sits at/over the border, then quit at the
        # variant's extra delay (phase spread).
        t0 = time.time() + 90
        mach = {}
        while time.time() < t0:
            d = _boxprobe(A, ox2 - 4, oy2 - 1, oz2 - 3, ox2 + 40, oy2 + 3, oz2 + 3, timeout=4)
            mach = _fm_locate(_fm_cells(d), oz2 - 3, oz2 + 3)
            if mach and max(p[0] for p in mach) >= 62:
                break
            run.sleep_ticks(3)
        run.sleep_ticks(v["delay"])
        pre = _fm_locate(scan(A, ox2, oy2, oz2, 60), oz2 - 3, oz2 + 3)
        A.quit()
        A.stop()
        del run.clients[A.name]
        run.sleep_ticks(15)
        C = run.client("BC%d" % i, (40.0, oy2 + 2.0, float(oz2)))
        run.wait_ready(C)
        run.sleep_ticks(60)
        post_c = _fm_locate(scan(C, ox2, oy2, oz2, 80), oz2 - 3, oz2 + 3)
        ok_c, why_c = _fm_alive(post_c)
        C.quit()
        C.stop()
        del run.clients[C.name]
        run.sleep_ticks(15)
        D = run.client("BD%d" % i, (40.0, oy2 + 2.0, float(oz2)))
        run.wait_ready(D)
        run.sleep_ticks(40)
        post_d = _fm_locate(scan(D, ox2, oy2, oz2, 80), oz2 - 3, oz2 + 3)
        ok_d, why_d = _fm_alive(post_d)
        mism = sorted("%s C=%s D=%s" % (p, post_c.get(p), post_d.get(p))
                      for p in set(post_c) | set(post_d) if post_c.get(p) != post_d.get(p))
        entry = dict(tag=tag,
                     pre=sorted("%s@%s" % (v2, p) for p, v2 in pre.items()),
                     post_c=sorted("%s@%s" % (v2, p) for p, v2 in post_c.items()),
                     post_d=sorted("%s@%s" % (v2, p) for p, v2 in post_d.items()),
                     ok_c=ok_c, why_c=why_c, ok_d=ok_d, why_d=why_d, mism=mism[:14])
        results.append((tag, entry))
        if not ok_c:
            failures.append((tag, pre, post_c))
            print("  [%s] BROKE(%s): post_c=%s" % (tag, why_c, entry["post_c"]), flush=True)
        A = D  # next cycle's quitter
    print("  results: %s" % json.dumps(results, default=str), flush=True)
    if failures:
        raise Fail("broken variants: %s" % [f[0] for f in failures])


SCENARIOS = [
    ("item_mirror_visuals", sc_item_mirror_visuals),
    ("item_pickup", sc_item_pickup),
    ("pickup_race", sc_pickup_race),
    ("item_transfer", sc_item_transfer),
    ("boundary_rest", sc_boundary_rest),
    ("ownership_flip_no_dup", sc_ownership_flip_no_dup),
    ("natural_mobs", sc_natural_mobs),
    ("natural_persist", sc_natural_persist),
    ("mob_hit_kill", sc_mob_hit_kill),
    ("cart_sync", sc_cart_sync),
    ("cart_ride", sc_cart_ride),
    ("boat_ride", sc_boat_ride),
    ("hostile_targets_remote", sc_hostile_targets_remote),
    ("health", sc_health),
    ("armor", sc_armor),
    ("avatar_swing", sc_avatar_swing),
    ("falling_block", sc_falling_block),
    ("tnt_explosion", sc_tnt_explosion),
    ("tnt_handover", sc_tnt_handover),
    ("piston_mover", sc_piston_mover),
    ("flying_machine_persist", sc_flying_machine_persist),
    ("redstone_clock_rejoin", sc_redstone_clock_rejoin),
    ("owner_sim_foreign_edit", sc_owner_sim_foreign_edit),
    ("owner_sim_cross_border", sc_owner_sim_cross_border),
    ("owner_sim_fluid", sc_owner_sim_fluid),
    ("timer_handoff_flip", sc_timer_handoff_flip),
    ("timer_button_logout_restart", sc_timer_button_logout_restart),
    ("timer_crash_fallback", sc_timer_crash_fallback),
    ("arrow_shoot", sc_arrow_shoot),
    ("arrow_mob_hit", sc_arrow_mob_hit),
    ("arrow_handover", sc_arrow_handover),
    ("persistence", sc_persistence),
    ("disconnect_cleanup", sc_disconnect_cleanup),
    ("first_view_correct", sc_first_view_correct),
    ("avatar_at_mob_cap", sc_avatar_at_mob_cap),
    ("dimension", sc_dimension),
    ("nether_spawner", sc_nether_spawner),
    ("containers", sc_containers),
    ("hopper_chain_owner", sc_hopper_chain_owner),
    ("hopper_cross_owner", sc_hopper_cross_owner),
    ("hopper_empty_pull_owner", sc_hopper_empty_pull_owner),
    ("hopper_pull_cross_owner", sc_hopper_pull_cross_owner),
    ("fortress_seed", sc_fortress_seed),
    ("container_handoff", sc_container_handoff),
    ("visitor_cas_reject", sc_visitor_cas_reject),
    ("sign_text", sc_sign_text),
    ("chat", sc_chat),
    ("weather", sc_weather),
]


def prune_artifacts():
    if os.environ.get("REP_DBG_AUTO_GC") == "0":
        return
    try:
        rep_dbg_gc.gc_mptest(log=sys.stderr, **rep_dbg_gc.mptest_env_kwargs())
    except Exception as e:
        print("mp-test: artifact gc failed: %s" % e, file=sys.stderr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-k", dest="filt", default=None, help="run scenarios matching substring")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--keep", action="store_true",
                    help="keep all artifact dirs for this invocation (later gc retention still applies)")
    args = ap.parse_args()

    if args.list:
        for name, _ in SCENARIOS:
            print(name)
        return 0

    prune_artifacts()

    for p in (SERVER, CLIENT):
        if not os.path.exists(p):
            print("missing binary: %s (run make linux server first, or make mp-test)" % p)
            return 2

    selected = [(n, f) for n, f in SCENARIOS if not args.filt or args.filt in n]
    if args.filt and not selected:
        print("no scenarios match -k %r" % args.filt)
        return 2

    fails = []
    for name, fn in selected:
        print("=== %s" % name, flush=True)
        run = Run(name, keep=args.keep)
        failed = False
        try:
            run.start_server()
            A = run.client("A", POS_A)
            B = run.client("B", POS_B)
            run.wait_ready(A, B)
            fn(run, A, B)
            print("  PASS", flush=True)
        except Fail as e:
            failed = True
            fails.append((name, str(e)))
            print("  FAIL: %s" % e, flush=True)
        except Exception as e:
            failed = True
            fails.append((name, "exception: %r" % e))
            print("  EXC: %r" % e, flush=True)
            import traceback
            traceback.print_exc()
        finally:
            run.teardown(failed)
    if not args.keep:
        prune_artifacts()
    if fails:
        print("\n%d scenario(s) failed:" % len(fails))
        for n, e in fails:
            print("  %s: %s" % (n, e))
        return 1
    print("\nAll scenarios passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
