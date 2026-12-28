#!/usr/bin/env python3
"""A fake TP-Link device on TPAP, TP-Link's newest login, for the plugin's tests.

It plays a KP125M(US) on firmware 1.4: plain HTTP (tls 0), the account
password (pake 2) asked for as its SHA-1 ("password_shadow" 2), SPAKE2+ on
P-256 with cipher suite 1, and AES-128-CCM session frames. This is the
device's side of the exchange (the verifier), written apart from the plugin's
C++ client; the curve points come from the cryptography package, as do HKDF
and AES-CCM. A KLAP handshake1 gets the small "200 OK" web page a real one
sends.

Tests steer it and read what it saw over plain JSON at /test/*.

Usage: fake_tpap.py PORT   (fake_discovery.py also serves it on its TPAP port)
"""

import base64
import hashlib
import hmac
import json
import secrets
import struct
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers.aead import AESCCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

USERNAME = "tpap@example.com"
PASSWORD = "Tp4p pass!"

# P-256
P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
A = P - 3
ORDER = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
G = (0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296,
     0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5)


def _point(sec1_hex):
    nums = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), bytes.fromhex(sec1_hex)).public_numbers()
    return (nums.x, nums.y)


M = _point("02886e2f97ace46e55ba9dd7242579f2993b64e16ef3dcab95afd497333d8fa12f")
N = _point("03d8bbd6c639c62937b04d997f38c3770719c629d7014d49a24b4f98baa1292b49")


def add(p, q):
    if p is None:
        return q
    if q is None:
        return p
    if p[0] == q[0] and (p[1] + q[1]) % P == 0:
        return None
    if p == q:
        k = (3 * p[0] * p[0] + A) * pow(2 * p[1], -1, P) % P
    else:
        k = (q[1] - p[1]) * pow(q[0] - p[0], -1, P) % P
    x = (k * k - p[0] - q[0]) % P
    return (x, (k * (p[0] - x) - p[1]) % P)


def mul(k, p):
    out = None
    while k:
        if k & 1:
            out = add(out, p)
        p = add(p, p)
        k >>= 1
    return out


def neg(p):
    return (p[0], (-p[1]) % P)


def enc(p):
    return b"\x04" + p[0].to_bytes(32, "big") + p[1].to_bytes(32, "big")


def dec(b):
    return _point(b.hex())


def len8le(b):
    return len(b).to_bytes(8, "little") + b


def hkdf(ikm, salt, info, length):
    return HKDF(algorithm=hashes.SHA256(), length=length, salt=salt, info=info).derive(ikm)


def fresh_state():
    return {
        # How the device behaves
        "tls": 0,
        "pake": [2],
        "passwd_id": 2,
        "stok": "",              # hand out this session id instead of a random one
        "drop_session": False,   # answer the next /ds request with a plain "session expired"
        # What the device saw
        "klap_tries": 0,
        "registers": 0,
        "shares": 0,
        "bad_shares": 0,
        "requests": [],
        # The device
        "device_on": False,
    }


LOCK = threading.Lock()
STATE = fresh_state()
SALT = secrets.token_bytes(16)
ITERATIONS = 10000
LOGIN = {}     # the login in progress
SESSIONS = {}  # stok -> AES key, base nonce


def secret_scalars():
    passcode = hashlib.sha1(PASSWORD.encode()).hexdigest().encode()
    out = hashlib.pbkdf2_hmac("sha256", passcode, SALT, ITERATIONS, 80)
    return int.from_bytes(out[:40], "big") % ORDER, int.from_bytes(out[40:], "big") % ORDER


def handle_smart(req):
    method = req.get("method")
    params = req.get("params") or {}
    if method == "get_device_info":
        return 0, {"device_on": STATE["device_on"], "model": "KP125M", "mac": "50-91-E3-00-00-03",
                   "nickname": base64.b64encode("Garage Plug".encode()).decode()}
    if method == "set_device_info":
        if "device_on" in params:
            STATE["device_on"] = bool(params["device_on"])
        return 0, {}
    if method == "get_child_device_list":
        return -1002, None
    return -1002, None


def login(params):
    sub = params.get("sub_method")
    if sub == "discover":
        return {"error_code": 0, "result": {"mac": "50-91-E3-00-00-03", "tpap": {
            "tls": STATE["tls"], "dac": 1, "noc": 1, "pake": STATE["pake"], "port": 80}}}
    if sub == "pake_register":
        STATE["registers"] += 1
        if params.get("passcode_type") != "userpw" or params.get("cipher_suites") != [1]:
            return {"error_code": -1008}
        w0, _ = secret_scalars()
        y = secrets.randbelow(ORDER - 1) + 1
        Y = add(mul(y, G), mul(w0, N))
        LOGIN.clear()
        LOGIN.update({"y": y, "Y": enc(Y), "user_random": base64.b64decode(params["user_random"]),
                      "dev_random": secrets.token_bytes(32)})
        extra = {"type": "password_shadow", "params": {"passwd_id": STATE["passwd_id"]}}
        return {"error_code": 0, "result": {
            "dev_random": base64.b64encode(LOGIN["dev_random"]).decode(),
            "dev_salt": base64.b64encode(SALT).decode(),
            "dev_share": base64.b64encode(LOGIN["Y"]).decode(),
            "iterations": ITERATIONS, "cipher_suites": 1, "encryption": "aes_128_ccm",
            "extra_crypt": extra}}
    if sub == "pake_share":
        STATE["shares"] += 1
        if not LOGIN:
            return {"error_code": -40401}
        w0, w1 = secret_scalars()
        x_enc = base64.b64decode(params["user_share"])
        X = dec(x_enc)
        y = LOGIN["y"]
        Z = mul(y, add(X, neg(mul(w0, M))))
        V = mul(y, mul(w1, G))
        context = hashlib.sha256(b"PAKE V1" + LOGIN["user_random"] + LOGIN["dev_random"]).digest()
        tt = (len8le(context) + len8le(b"") + len8le(b"") + len8le(enc(M)) + len8le(enc(N)) + len8le(x_enc)
              + len8le(LOGIN["Y"]) + len8le(enc(Z)) + len8le(enc(V)) + len8le(w0.to_bytes(32, "big")))
        k_main = hashlib.sha256(tt).digest()
        keys = hkdf(k_main, b"\x00" * 32, b"ConfirmationKeys", 64)
        expected = hmac.new(keys[:32], LOGIN["Y"], hashlib.sha256).digest()
        if not hmac.compare_digest(expected, base64.b64decode(params["user_confirm"])):
            STATE["bad_shares"] += 1
            LOGIN.clear()
            return {"error_code": -40411}
        shared = hkdf(k_main, b"\x00" * 32, b"SharedKey", 32)
        stok = STATE["stok"] or secrets.token_hex(8)
        SESSIONS[stok] = (hkdf(shared, b"tp-kdf-salt-aes128-key", b"tp-kdf-info-aes128-key", 16),
                          hkdf(shared, b"tp-kdf-salt-aes128-iv", b"tp-kdf-info-aes128-iv", 12))
        LOGIN.clear()
        return {"error_code": 0, "result": {
            "dev_confirm": base64.b64encode(hmac.new(keys[32:], x_enc, hashlib.sha256).digest()).decode(),
            "stok": stok, "start_seq": 41}}
    return {"error_code": -1008}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, status, body, content_type="application/octet-stream"):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def json_reply(self, obj, status=200):
        self.reply(status, json.dumps(obj).encode(), "application/json")

    def do_GET(self):
        if self.path == "/test/state":
            with LOCK:
                return self.json_reply(STATE)
        self.reply(404, b"")

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        with LOCK:
            if self.path == "/test/reset":
                STATE.clear()
                STATE.update(fresh_state())
                SESSIONS.clear()
                LOGIN.clear()
                return self.json_reply({})
            if self.path == "/test/set":
                STATE.update(json.loads(body))
                return self.json_reply({})
            if self.path.startswith("/app/"):
                # KLAP: turned down with a small page, as a real one does.
                STATE["klap_tries"] += 1
                return self.reply(200, b"<html><body><center>200 OK</center></body></html>", "text/html")
            if self.path == "/":
                req = json.loads(body)
                if req.get("method") != "login":
                    return self.json_reply({"error_code": -1002})
                return self.json_reply(login(req.get("params") or {}))
            if self.path.startswith("/stok=") and self.path.endswith("/ds"):
                stok = self.path[len("/stok="):-len("/ds")]
                if stok not in SESSIONS or STATE["drop_session"]:
                    STATE["drop_session"] = False
                    SESSIONS.pop(stok, None)
                    return self.json_reply({"error_code": -40401})
                key, base = SESSIONS[stok]
                seq = struct.unpack(">I", body[:4])[0]
                nonce = base[:8] + body[:4]
                try:
                    req = json.loads(AESCCM(key, tag_length=16).decrypt(nonce, body[4:], None))
                except Exception:
                    return self.json_reply({"error_code": -1005})
                STATE["requests"].append(req)
                code, result = handle_smart(req)
                out = {"error_code": code}
                if result is not None:
                    out["result"] = result
                frame = struct.pack(">I", seq) + AESCCM(key, tag_length=16).encrypt(
                    nonce, json.dumps(out).encode(), None)
                return self.reply(200, frame)
        self.reply(404, b"")


def serve(port):
    ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()


if __name__ == "__main__":
    serve(int(sys.argv[1]))
