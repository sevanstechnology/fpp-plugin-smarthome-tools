#!/usr/bin/env python3
"""Fake WiZ devices for the plugin's tests.

Each device listens on its own loopback address (127.0.0.x) on PORT and
answers like a WiZ bulb or plug: registration, getSystemConfig, getPilot and
setPilot, with WiZ's own range checks on setPilot. Real devices leave
moduleName out of their registration reply, and so does this one.

Tests steer it with extra methods any device answers:
  test_log    -> {"result": {"pilots": [setPilot params...]}}, then clears it
  test_set    -> params: {"drop": N} ignore the next N requests,
                 {"silent": true/false} stop/start answering at all
  test_reset  -> forget everything

Usage: fake_wiz.py PORT IP:MODULE:MAC [IP:MODULE:MAC ...]
"""
import json
import socket
import sys
import threading

LOCK = threading.Lock()


class Device:
    def __init__(self, ip, module, mac):
        self.ip, self.module, self.mac = ip, module, mac
        self.reset()

    def reset(self):
        self.pilot = {"state": False, "dimming": 100, "temp": 2700}
        self.pilots = []
        self.drop = 0
        self.silent = False

    def handle(self, req):
        method = req.get("method")
        params = req.get("params") or {}
        if method == "test_log":
            out, self.pilots = self.pilots, []
            return {"method": method, "result": {"pilots": out}}
        if method == "test_set":
            if "drop" in params:
                self.drop = int(params["drop"])
            if "silent" in params:
                self.silent = bool(params["silent"])
            return {"method": method, "result": {"success": True}}
        if method == "test_reset":
            self.reset()
            return {"method": method, "result": {"success": True}}
        if self.silent:
            return None
        if self.drop > 0:
            self.drop -= 1
            return None
        if method == "registration":
            return {"method": method, "env": "pro", "result": {"mac": self.mac, "success": True}}
        if method == "getSystemConfig":
            return {"method": method, "env": "pro", "result": {
                "mac": self.mac, "homeId": 1234, "roomId": 55, "moduleName": self.module,
                "fwVersion": "1.31.0", "groupId": 0, "ping": 0}}
        if method == "getPilot":
            r = dict(self.pilot)
            r.update({"mac": self.mac, "rssi": -60})
            return {"method": method, "env": "pro", "result": r}
        if method == "setPilot":
            bad = (("dimming" in params and not 10 <= params["dimming"] <= 100) or
                   any(k in params and not 0 <= params[k] <= 255 for k in ("r", "g", "b", "c", "w")) or
                   ("temp" in params and not 2200 <= params["temp"] <= 6500) or
                   ("SOCKET" in self.module and any(k != "state" for k in params)))
            if bad:
                return {"method": method, "env": "pro", "error": {"code": -32602, "message": "Invalid params"}}
            self.pilots.append(params)
            self.pilot.update(params)
            return {"method": method, "env": "pro", "result": {"success": True}}
        return {"method": method, "env": "pro", "error": {"code": -32601, "message": "Method not found"}}


def serve(dev, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((dev.ip, port))
    while True:
        data, addr = s.recvfrom(4096)
        try:
            req = json.loads(data)
        except ValueError:
            continue
        with LOCK:
            reply = dev.handle(req)
        if reply is not None:
            s.sendto(json.dumps(reply).encode(), addr)


def main():
    port = int(sys.argv[1])
    threads = []
    for spec in sys.argv[2:]:
        ip, module, mac = spec.split(":")
        t = threading.Thread(target=serve, args=(Device(ip, module, mac), port), daemon=True)
        t.start()
        threads.append(t)
    print("fake WiZ devices on port %d: %s" % (port, ", ".join(sys.argv[2:])), flush=True)
    for t in threads:
        t.join()


if __name__ == "__main__":
    main()
