#!/usr/bin/env python3
"""Fake Govee, LIFX, Twinkly, Shelly (Gen1 + Gen2), Tasmota, Yeelight and Hue
devices for tests/sh/drivers_tests.cpp. Each speaks its brand's real local
protocol on test ports, and records what it was told. Any of them answers
GET http://127.0.0.9:18099/log?brand=X with what it saw (and clears it).

Layout (all on loopback):
  Govee     127.0.0.1  UDP 14001 scan, replies to the sender on 14002, control 14003
  LIFX      127.0.0.1  UDP 56701
  Twinkly   127.0.0.1  UDP 15555 discovery, HTTP 18090, real-time UDP 17777
  Shelly 1  127.0.0.3  HTTP 18091 (Gen1 SHSW-25, two relays)
  Shelly 2  127.0.0.4  HTTP 18091 (Gen2 Plus RGBW PM, rgb:0)
  Tasmota   127.0.0.5  HTTP 18091 (RGB bulb)
  Yeelight  127.0.0.1  UDP 11982 SSDP, TCP 15443 control
  Hue       127.0.0.6  HTTP 18091 bridge with two lights
  WLED      127.0.0.7  HTTP 18091, DDP UDP 14048 (found by asking each address)
  WLED      127.0.0.8  HTTP 18091, mDNS UDP 15353 (found only by mDNS)
  FPP       127.0.0.10 HTTP 18091 /json/info as brand "FPP" (must not count as WLED)
"""
import base64
import sys
import json
import socket
import struct
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

# "python3 fake_brands.py" = the test layout above. "python3 fake_brands.py real
# govee lifx ..." = only those brands, on 0.0.0.0 and their real ports, for a
# container of its own on a Docker network (log server on :18099).
REAL = len(sys.argv) > 1 and sys.argv[1] == "real"
WANT = set(sys.argv[2:]) if REAL else None
ANY = "0.0.0.0"
P = {"govee_scan": 4001 if REAL else 14001, "govee_reply": 4002 if REAL else 14002, "govee_ctl": 4003 if REAL else 14003,
     "lifx": 56700 if REAL else 56701, "tw_disc": 5555 if REAL else 15555, "tw_http": 80 if REAL else 18090,
     "tw_rt": 7777 if REAL else 17777, "http": 80 if REAL else 18091, "yl_ssdp": 1982 if REAL else 11982,
     "yl_tcp": 55443 if REAL else 15443, "ddp": 4048 if REAL else 14048, "mdns": 5353 if REAL else 15353}


def ip(test_ip):
    return ANY if REAL else test_ip


MYIP = "127.0.0.1"
if REAL:
    try:
        _s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        _s.connect(("10.255.255.255", 1))
        MYIP = _s.getsockname()[0]
    except OSError:
        pass

LOCK = threading.Lock()
LOG = {k: [] for k in ("govee", "lifx", "twinkly", "twinkly_rt", "shelly1", "shelly2", "tasmota", "yeelight", "hue", "wled", "wled_ddp")}


def log(brand, item):
    with LOCK:
        LOG[brand].append(item)


def thread(fn, *a):
    threading.Thread(target=fn, args=a, daemon=True).start()


# ---- Govee -------------------------------------------------------------------
def govee():
    scan = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    scan.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    scan.bind((ip("127.0.0.1"), P["govee_scan"]))
    ctl = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    ctl.bind((ip("127.0.0.1"), P["govee_ctl"]))
    state = {"onOff": 0, "brightness": 100}

    def scans():
        while True:
            data, addr = scan.recvfrom(4096)
            msg = json.loads(data)["msg"]
            if msg["cmd"] == "scan":
                reply = {"msg": {"cmd": "scan", "data": {"ip": MYIP, "device": "1F:80:C5:32:32:36:72:4E", "sku": "H6159", "bleVersionHard": "3.01.01",
                                                          "wifiVersionSoft": "1.02.11"}}}
                scan.sendto(json.dumps(reply).encode(), (addr[0], P["govee_reply"]))

    thread(scans)
    while True:
        data, addr = ctl.recvfrom(4096)
        msg = json.loads(data)["msg"]
        if msg["cmd"] == "devStatus":
            reply = {"msg": {"cmd": "devStatus", "data": dict(state, color={"r": 0, "g": 0, "b": 0}, colorTemInKelvin=0)}}
            ctl.sendto(json.dumps(reply).encode(), (addr[0], P["govee_reply"]))
        else:
            log("govee", msg)
            if msg["cmd"] == "turn":
                state["onOff"] = int(msg["data"]["value"])
            if msg["cmd"] == "brightness":
                state["brightness"] = int(msg["data"]["value"])


# ---- LIFX --------------------------------------------------------------------
LIFX_MAC = bytes.fromhex("d073d5112233")


def lifx():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((ip("127.0.0.1"), P["lifx"]))
    st = {"power": 0, "hsbk": (0, 0, 65535, 3500)}

    def reply(addr, req_hdr, typ, payload=b""):
        size = 36 + len(payload)
        frame = struct.pack("<HHI", size, 1024 | (1 << 12), struct.unpack("<I", req_hdr[4:8])[0])
        addr_part = LIFX_MAC + b"\0\0" + b"\0" * 6 + bytes([0, req_hdr[23]])
        proto = b"\0" * 8 + struct.pack("<HH", typ, 0)
        s.sendto(frame + addr_part + proto + payload, addr)

    while True:
        data, addr = s.recvfrom(4096)
        if len(data) < 36:
            continue
        size, proto = struct.unpack("<HH", data[:4])
        typ = struct.unpack("<H", data[32:34])[0]
        flags = data[22]
        if size != len(data) or (proto & 0xFFF) != 1024:
            continue
        if typ == 2:      # GetService
            reply(addr, data, 3, struct.pack("<BI", 1, P["lifx"]))
        elif typ == 101:  # GetLight
            label = b"Living Room Lamp".ljust(32, b"\0")
            reply(addr, data, 107, struct.pack("<HHHHhH", *st["hsbk"], 0, st["power"]) + label + b"\0" * 8)
        elif typ == 102:  # SetColor
            h, sa, b, k, dur = struct.unpack("<HHHHI", data[37:49])
            st["hsbk"] = (h, sa, b, k)
            log("lifx", {"type": "SetColor", "h": h, "s": sa, "b": b, "k": k})
            if flags & 2:
                reply(addr, data, 45)
        elif typ == 117:  # SetLightPower
            level, dur = struct.unpack("<HI", data[36:42])
            st["power"] = level
            log("lifx", {"type": "SetLightPower", "level": level})
            if flags & 2:
                reply(addr, data, 45)


# ---- Twinkly -----------------------------------------------------------------
TW = {"token": base64.b64encode(b"ABCDEFGH").decode(), "verified": False, "mode": "movie", "color": None}


def twinkly_discovery():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((ip("127.0.0.1"), P["tw_disc"]))
    while True:
        data, addr = s.recvfrom(1024)
        if data == b"\x01discover":
            s.sendto(bytes([1, 0, 0, 127]) + b"OK" + b"Twinkly_Tree\0", addr)


def twinkly_rt():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((ip("127.0.0.1"), P["tw_rt"]))
    while True:
        data, _ = s.recvfrom(4096)
        ok = data[0] == 3 and data[1:9] == b"ABCDEFGH" and TW["mode"] == "rt"
        log("twinkly_rt", {"ok": ok, "frag": data[11], "bytes": len(data) - 12, "first": list(data[12:15])})


class Base(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def send_json(self, obj, status=200):
        b = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(b)
        self.close_connection = True


class Twinkly(Base):
    def authed(self):
        return self.headers.get("X-Auth-Token") == TW["token"] and TW["verified"]

    def do_GET(self):
        p = urlparse(self.path).path
        if p == "/xled/v1/gestalt":
            self.send_json({"product_name": "Twinkly", "device_name": "Twinkly_Tree", "mac": "98:cd:ac:01:02:03",
                            "number_of_led": 400, "led_profile": "RGB", "product_code": "TWS400STP", "code": 1000})
        elif p == "/xled/v1/led/mode":
            if not self.authed():
                return self.send_json({"code": 1104}, 401)
            self.send_json({"mode": TW["mode"], "code": 1000})
        else:
            self.send_json({}, 404)

    def do_POST(self):
        p = urlparse(self.path).path
        b = json.loads(self.body() or b"{}")
        if p == "/xled/v1/login":
            TW["verified"] = False
            self.send_json({"authentication_token": TW["token"], "challenge-response": "abc",
                            "authentication_token_expires_in": 14400, "code": 1000})
        elif p == "/xled/v1/verify":
            if self.headers.get("X-Auth-Token") == TW["token"] and b.get("challenge-response") == "abc":
                TW["verified"] = True
                self.send_json({"code": 1000})
            else:
                self.send_json({"code": 1104}, 401)
        elif not self.authed():
            self.send_json({"code": 1104}, 401)
        elif p == "/xled/v1/led/mode":
            TW["mode"] = b["mode"]
            log("twinkly", {"mode": b["mode"]})
            self.send_json({"code": 1000})
        elif p == "/xled/v1/led/color":
            TW["color"] = b
            log("twinkly", {"color": b})
            self.send_json({"code": 1000})
        else:
            self.send_json({"code": 1102}, 404)


# ---- Shelly ------------------------------------------------------------------
SH1 = {"relays": [{"ison": False}, {"ison": False}]}
SH2 = {"rgb:0": {"id": 0, "output": False, "rgb": [255, 255, 255], "brightness": 100}}


class Shelly1(Base):
    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        if u.path == "/shelly":
            self.send_json({"type": "SHSW-25", "mac": "C45BBE6A0B1C", "auth": False, "fw": "20230913", "num_outputs": 2})
        elif u.path == "/settings":
            self.send_json({"name": "Garage Relays"})
        elif u.path == "/status":
            self.send_json({"relays": SH1["relays"], "mac": "C45BBE6A0B1C"})
        elif u.path.startswith("/relay/"):
            i = int(u.path.split("/")[2])
            SH1["relays"][i]["ison"] = q.get("turn") == "on"
            log("shelly1", {"relay": i, "turn": q.get("turn")})
            self.send_json(SH1["relays"][i])
        else:
            self.send_json({}, 404)


class Shelly2(Base):
    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        if u.path == "/shelly":
            self.send_json({"name": "Porch RGB", "id": "shellyplusrgbwpm-a0b1c2", "mac": "A0B1C2D3E4F5",
                            "model": "SNDC-0D4P10WW", "gen": 2, "app": "PlusRGBWPM", "auth_en": False})
        elif u.path == "/rpc/Shelly.GetStatus":
            self.send_json(dict(SH2, sys={"mac": "A0B1C2D3E4F5"}))
        elif u.path == "/rpc/RGB.GetStatus":
            self.send_json(SH2["rgb:0"])
        else:
            self.send_json({}, 404)

    def do_POST(self):
        b = json.loads(self.body())
        log("shelly2", b)
        if b["method"] == "RGB.Set":
            prm = dict(b["params"])
            prm.pop("id", None)
            if "on" in prm:
                prm["output"] = prm.pop("on")  # Gen2 reports the state as "output"
            SH2["rgb:0"].update(prm)
            self.send_json({"id": b["id"], "result": {}})
        else:
            self.send_json({"id": b["id"], "error": {"code": 404, "message": "No handler"}})


# ---- Tasmota -----------------------------------------------------------------
TAS = {"POWER": "OFF", "Dimmer": 100, "Color": "FFFFFF"}


class Tasmota(Base):
    def do_GET(self):
        u = urlparse(self.path)
        if u.path != "/cm":
            return self.send_json({}, 404)
        cmnd = parse_qs(u.query).get("cmnd", [""])[0]
        if cmnd == "Status 0":
            return self.send_json({"Status": {"DeviceName": "Desk Bulb", "FriendlyName": ["Desk Bulb"], "Module": 18},
                                   "StatusNET": {"IPAddress": "127.0.0.5", "Mac": "84:F3:EB:11:22:33"},
                                   "StatusFWR": {"Hardware": "ESP8266EX"},
                                   "StatusSTS": dict(TAS, HSBColor="0,0,100")})
        if cmnd == "Status 11":
            return self.send_json({"StatusSTS": TAS})
        log("tasmota", cmnd)
        for part in cmnd.replace("Backlog ", "").split(";"):
            k, _, v = part.strip().partition(" ")
            if k == "Power":
                TAS["POWER"] = v.upper()
            elif k == "Color":
                TAS["Color"] = v
            elif k == "Dimmer":
                TAS["Dimmer"] = int(v)
            elif k not in ("CT",):
                return self.send_json({"Command": "Unknown"})
        self.send_json({"POWER": TAS["POWER"]})


# ---- Yeelight ----------------------------------------------------------------
YL = {"power": "off", "bright": "100"}


def yeelight_ssdp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((ip("127.0.0.1"), P["yl_ssdp"]))
    while True:
        data, addr = s.recvfrom(2048)
        if b"M-SEARCH" in data and b"wifi_bulb" in data:
            s.sendto((
                "HTTP/1.1 200 OK\r\nCache-Control: max-age=3600\r\nLocation: yeelight://" + MYIP + ":" + str(P["yl_tcp"]) + "\r\n"
                "Server: POSIX UPnP/1.0 YGLC/1\r\nid: 0x000000000015243f\r\nmodel: color\r\nfw_ver: 18\r\n"
                "support: get_prop set_power set_rgb set_bright set_ct_abx\r\npower: off\r\nbright: 100\r\n"
                "name: " + base64.b64encode(b"Bedroom Bulb").decode() + "\r\n\r\n").encode(), addr)


def yeelight_tcp():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((ip("127.0.0.1"), P["yl_tcp"]))
    srv.listen(8)
    while True:
        c, _ = srv.accept()
        line = c.makefile().readline()
        req = json.loads(line)
        log("yeelight", req)
        if req["method"] == "get_prop":
            res = [YL["power"], YL["bright"]]
        else:
            if req["method"] == "set_power":
                YL["power"] = req["params"][0]
            if req["method"] == "set_bright":
                YL["bright"] = str(req["params"][0])
            res = ["ok"]
        c.sendall((json.dumps({"id": req["id"], "result": res}) + "\r\n").encode())
        c.close()


# ---- Hue ---------------------------------------------------------------------
HUE = {"user": "fppuser123", "link": False,
       "lights": {"1": {"name": "Porch Hue", "type": "Extended color light", "modelid": "LCA001",
                        "uniqueid": "00:17:88:01:0a:0b:0c:0d-0b", "state": {"on": False, "bri": 254, "reachable": True}},
                  "3": {"name": "Hall Hue", "type": "Dimmable light", "modelid": "LWB010",
                        "uniqueid": "00:17:88:01:0a:0b:0c:0e-0b", "state": {"on": True, "bri": 100, "reachable": True}}}}


class Hue(Base):
    def do_GET(self):
        p = urlparse(self.path).path.split("/")
        if self.path == "/api/config":
            return self.send_json({"name": "Hue Bridge Test", "bridgeid": "001788FFFE0A0B0C", "mac": "00:17:88:0a:0b:0c",
                                   "modelid": "BSB002", "apiversion": "1.65.0"})
        if len(p) >= 4 and p[1] == "api" and p[3] == "lights":
            if p[2] != HUE["user"]:
                return self.send_json([{"error": {"type": 1, "description": "unauthorized user"}}])
            if len(p) == 4:
                return self.send_json(HUE["lights"])
            return self.send_json(HUE["lights"].get(p[4], {}))
        self.send_json({}, 404)

    def do_POST(self):
        self.body()
        if self.path == "/api":
            if HUE["link"]:
                return self.send_json([{"success": {"username": HUE["user"]}}])
            return self.send_json([{"error": {"type": 101, "description": "link button not pressed"}}])
        if self.path == "/test/link":
            HUE["link"] = True
            return self.send_json({})
        self.send_json({}, 404)

    def do_PUT(self):
        p = urlparse(self.path).path.split("/")
        b = json.loads(self.body())
        if p[2] != HUE["user"]:
            return self.send_json([{"error": {"type": 1}}])
        log("hue", {"light": p[4], "state": b})
        HUE["lights"][p[4]]["state"].update({k: v for k, v in b.items() if k != "transitiontime"})
        self.send_json([{"success": {f"/lights/{p[4]}/state/{k}": v}} for k, v in b.items()])


# ---- WLED --------------------------------------------------------------------
WL = {
    "127.0.0.7": {"name": "Porch Arch", "mac": "a4cf12001122", "count": 150, "rgbw": False, "matrix": None,
                  "state": {"on": False, "bri": 128, "ps": -1, "seg": [{"id": 0, "col": [[255, 160, 0]], "fx": 9}]}},
    "127.0.0.8": {"name": "Window Matrix", "mac": "a4cf12003344", "count": 256, "rgbw": True, "matrix": {"w": 16, "h": 16},
                  "state": {"on": True, "bri": 200, "ps": 3, "seg": [{"id": 0, "col": [[0, 0, 255]], "fx": 0}]}},
    # FPP answers /json/info as well, as brand "FPP": not a WLED.
    "127.0.0.10": {"name": "FPP", "mac": "c2f9715ffe27", "count": 1, "rgbw": False, "matrix": None, "brand": "FPP",
                   "state": {"on": True, "bri": 128, "ps": -1, "seg": []}},
}
WL_PRESETS = {"0": {}, "1": {"n": "Warm White", "on": True}, "3": {"n": "Candy Cane", "on": True}, "12": {"on": True}}


class Wled(Base):
    def dev(self):
        return WL["127.0.0.7" if REAL else self.server.server_address[0]]

    def info(self):
        d = self.dev()
        leds = {"count": d["count"], "rgbw": d["rgbw"], "fps": 42}
        if d["matrix"]:
            leds["matrix"] = d["matrix"]
        return {"ver": "0.15.0", "name": d["name"], "brand": d.get("brand", "WLED"), "product": "FOSS", "arch": "esp32",
                "mac": d["mac"], "leds": leds, "live": False}

    def do_GET(self):
        p = urlparse(self.path).path
        if p == "/json/info":
            self.send_json(self.info())
        elif p == "/json/state":
            self.send_json(self.dev()["state"])
        elif p == "/json/si":
            self.send_json({"state": self.dev()["state"], "info": self.info()})
        elif p == "/presets.json":
            self.send_json(WL_PRESETS)
        else:
            self.send_json({}, 404)

    def do_POST(self):
        p = urlparse(self.path).path
        if p != "/json/state":
            return self.send_json({}, 404)
        b = json.loads(self.body() or b"{}")
        st = self.dev()["state"]
        for k in ("on", "bri", "ps"):
            if k in b:
                st[k] = b[k]
        if isinstance(b.get("seg"), dict):
            st["seg"][0].update(b["seg"])
        log("wled", {"ip": self.dev()["mac"], "body": b})
        self.send_json({"success": True})


def wled_ddp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((ip("127.0.0.7"), P["ddp"]))
    while True:
        data, _ = s.recvfrom(2048)
        off = struct.unpack(">I", data[4:8])[0]
        n = struct.unpack(">H", data[8:10])[0]
        log("wled_ddp", {"flags": data[0], "type": data[2], "offset": off, "len": n, "push": bool(data[0] & 1),
                         "first": list(data[10:13])})


def wled_mdns():
    # Answers a PTR question for _wled._tcp.local, to the port it came from.
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((ip("127.0.0.8"), P["mdns"]))
    while True:
        data, addr = s.recvfrom(2048)
        if b"\x05_wled\x04_tcp\x05local" in data and not data[2] & 0x80:
            name = b"\x0dWindow-Matrix\x05_wled\x04_tcp\x05local\x00"
            ans = b"\x05_wled\x04_tcp\x05local\x00" + struct.pack(">HHIH", 12, 1, 120, len(name)) + name
            s.sendto(struct.pack(">HHHHHH", 0, 0x8400, 0, 1, 0, 0) + ans, addr)


class Log(Base):
    def do_GET(self):
        q = parse_qs(urlparse(self.path).query)
        b = q.get("brand", [""])[0]
        with LOCK:
            out, LOG[b] = LOG.get(b, []), []
        self.send_json(out)

    def do_POST(self):
        self.body()
        if self.path == "/hue/link":
            HUE["link"] = True
        self.send_json({})


def http(ip, port, handler):
    ThreadingHTTPServer((ip, port), handler).serve_forever()


if REAL:
    udp = {"govee": [govee], "lifx": [lifx], "twinkly": [twinkly_discovery, twinkly_rt], "yeelight": [yeelight_ssdp, yeelight_tcp], "wled": [wled_ddp]}
    web = {"twinkly": Twinkly, "shelly1": Shelly1, "shelly2": Shelly2, "tasmota": Tasmota, "hue": Hue, "wled": Wled}
    for b in WANT:
        for fn in udp.get(b, []):
            thread(fn)
        if b in web:
            thread(http, ANY, P["tw_http"] if b == "twinkly" else P["http"], web[b])
    print("fake brands (real ports):", " ".join(sorted(WANT)), flush=True)
    http(ANY, 18099, Log)
else:
    for fn in (govee, lifx, twinkly_discovery, twinkly_rt, yeelight_ssdp, yeelight_tcp, wled_ddp, wled_mdns):
        thread(fn)
    thread(http, "127.0.0.1", 18090, Twinkly)
    thread(http, "127.0.0.3", 18091, Shelly1)
    thread(http, "127.0.0.4", 18091, Shelly2)
    thread(http, "127.0.0.5", 18091, Tasmota)
    thread(http, "127.0.0.6", 18091, Hue)
    thread(http, "127.0.0.7", 18091, Wled)
    thread(http, "127.0.0.8", 18091, Wled)
    thread(http, "127.0.0.10", 18091, Wled)
    print("fake brands up", flush=True)
    http("127.0.0.9", 18099, Log)
