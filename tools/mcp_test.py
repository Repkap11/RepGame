#!/usr/bin/env python3
"""MCP attach end-to-end test driver for RepGame.

Launches a headless flat-world client through `tools/rep-dbg script
tests/mcp/attach.rds` with the in-game MCP listener on (REPGAME_MCP=1,
REPGAME_MCP_SOCKET=<scratch>/sock), then runs `RepGame --mcp` as a fake
agent over stdio JSON-RPC: initialize -> next_request (picks up the
script's `/ai build a stone platform`) -> place_blocks -> say ->
finish_request. The scenario file asserts the blocks and the [AI] chat
line, then types `/ai undo` and asserts the cells are air again.

Usage: tools/mcp_test.py [--build release|debug|tsan]
Scratch: /tmp/repgame/mcp_test/ (socket, shim stderr log, rep-dbg runs).
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRATCH = "/tmp/repgame/mcp_test"
SOCK = os.path.join(SCRATCH, "sock")
SCENARIO = os.path.join(ROOT, "tests/mcp/attach.rds")


class Shim:
    """`RepGame --mcp` subprocess: line-delimited JSON-RPC on stdio."""

    def __init__(self, binary, sock):
        env = dict(os.environ)
        env["REPGAME_MCP_SOCKET"] = sock
        self.log = open(os.path.join(SCRATCH, "shim_stderr.log"), "w")
        self.proc = subprocess.Popen(
            [binary, "--mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=self.log, env=env, text=True)
        self.next_id = 1

    def call(self, method, params=None, timeout=70):
        rid = self.next_id
        self.next_id += 1
        msg = {"jsonrpc": "2.0", "id": rid, "method": method}
        if params is not None:
            msg["params"] = params
        self.proc.stdin.write(json.dumps(msg) + "\n")
        self.proc.stdin.flush()
        deadline = time.time() + timeout
        while time.time() < deadline:
            line = self.proc.stdout.readline()
            if line == "":
                raise RuntimeError("shim exited; see %s" % self.log.name)
            line = line.strip()
            if not line:
                continue
            try:
                resp = json.loads(line)
            except json.JSONDecodeError:
                continue
            if resp.get("id") == rid:
                return resp
        raise TimeoutError("shim call %s timed out" % method)

    def close(self):
        try:
            self.proc.terminate()
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()
        self.log.close()


def wait_for(path, timeout=90):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.exists(path):
            return True
        time.sleep(0.2)
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default="release",
                    choices=["release", "debug", "tsan"])
    args = ap.parse_args()
    binary = os.path.join(ROOT, "out/linux/%s/RepGame" % args.build)
    if not os.path.exists(binary):
        print("mcp-test: no binary at %s (build first)" % binary, file=sys.stderr)
        return 2

    os.makedirs(SCRATCH, exist_ok=True)
    if os.path.exists(SOCK):
        os.unlink(SOCK)

    game_log = open(os.path.join(SCRATCH, "rep_dbg.log"), "w")
    game = subprocess.Popen(
        [os.path.join(ROOT, "tools/rep-dbg"), "script", SCENARIO,
         "--build", args.build, "--name", "mcp_attach", "--flat",
         "--root", os.path.join(SCRATCH, "runs"),
         "--env", "REPGAME_MCP=1",
         "--env", "REPGAME_MCP_SOCKET=%s" % SOCK,
         "--timeout", "240"],
        stdout=game_log, stderr=subprocess.STDOUT, cwd=ROOT)

    shim = None
    try:
        if not wait_for(SOCK, timeout=120):
            print("mcp-test: game socket never appeared", file=sys.stderr)
            return 1
        shim = Shim(binary, SOCK)

        resp = shim.call("initialize", {
            "protocolVersion": "2025-03-26",
            "clientInfo": {"name": "mcp-test", "version": "0"},
            "capabilities": {}})
        assert "result" in resp, resp

        # next_request parks until the script types `/ai ...`; keep
        # polling across empty timeouts (sanitizer builds tick slower).
        req = None
        for _ in range(6):
            resp = shim.call("tools/call", {"name": "next_request",
                                            "arguments": {"timeout_s": 55}},
                             timeout=120)
            sc = resp.get("result", {}).get("structuredContent", {})
            req = sc.get("request") or (sc if sc.get("request_id") else None)
            if req:
                break
        if not req:
            print("mcp-test: next_request got no request: %s" % resp,
                  file=sys.stderr)
            return 1
        print("mcp-test: agent got request %s: %s" % (req["request_id"],
                                                      req["prompt"]))

        blocks = [{"x": x, "y": 1, "z": z, "block": "stone"}
                  for x in (5, 6, 7) for z in (5, 6)]
        resp = shim.call("tools/call", {"name": "place_blocks",
                                        "arguments": {"blocks": blocks}},
                         timeout=30)
        sc = resp["result"].get("structuredContent", {})
        if sc.get("placed") != 6:
            print("mcp-test: place_blocks placed=%s: %s"
                  % (sc.get("placed"), sc), file=sys.stderr)
            return 1

        shim.call("tools/call", {"name": "say",
                                 "arguments": {"text": "stone platform done"}})
        # Leave the request open a few seconds so the scenario can
        # screenshot the "working" badge deterministically.
        time.sleep(4)
        shim.call("tools/call", {"name": "finish_request",
                                 "arguments": {"request_id": req["request_id"],
                                               "summary": "stone platform done"}})
        print("mcp-test: agent finished; waiting for scenario asserts")

        game.wait(timeout=240)
        if game.returncode != 0:
            print("mcp-test: scenario failed (rc=%d), see %s"
                  % (game.returncode, game_log.name), file=sys.stderr)
            return 1
        print("mcp-test: PASS")
        return 0
    finally:
        if shim is not None:
            shim.close()
        if game.poll() is None:
            game.terminate()
            try:
                game.wait(timeout=10)
            except subprocess.TimeoutExpired:
                game.kill()
        game_log.close()


if __name__ == "__main__":
    sys.exit(main())
