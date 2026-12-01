#!/usr/bin/env python3
"""Answers TP-Link discovery probes on 127.0.0.1 for test_discovery.php.

LEGACY_PORT answers like a Kasa HS300 strip (XOR get_sysinfo); TDP_PORT checks
the probe the way a Tapo device would (header, CRC, RSA key) and answers like a
Tapo P110. The optional TPAP ports play a device on TP-Link's newest login
(TPAP): its discovery reply says so, and its KLAP handshake1 gets a small
"200 OK" web page, as a real HS200 does.
Usage: fake_discovery.py LEGACY_PORT TDP_PORT [TPAP_TDP_PORT TPAP_HTTP_PORT]
"""
import binascii
import json
import socket
import struct
import sys
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer

from cryptography.hazmat.primitives.serialization import load_pem_public_key


def xor_encrypt(b):
    key = 171
    out = bytearray()
    for c in b:
        key ^= c
        out.append(key)
    return bytes(out)


def xor_decrypt(b):
    key = 171
    out = bytearray()
    for c in b:
        out.append(key ^ c)
        key = c
    return bytes(out)


def legacy(port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    while True:
        data, addr = s.recvfrom(65535)
        if json.loads(xor_decrypt(data)) != {"system": {"get_sysinfo": {}}}:
            continue
        info = {"system": {"get_sysinfo": {"alias": "Porch Strip", "model": "HS300(US)", "mic_type": "IOT.SMARTPLUGSWITCH",
                                           "mac": "AA:BB:CC:00:00:01",
                                           "children": [{"id": "1", "alias": "Tree"}, {"id": "2", "alias": "Wreath"},
                                                        {"id": "3"}]}}}
        s.sendto(xor_encrypt(json.dumps(info).encode()), addr)


def tdp(port, enc="KLAP", model="P110(US)", mac="AA-BB-CC-00-00-02"):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    while True:
        data, addr = s.recvfrom(65535)
        version, msg_type, op, size, flags, _pad, _serial, crc = struct.unpack(">BBHHBBII", data[:16])
        check = bytearray(data)
        check[12:16] = struct.pack(">I", 0x5A6B7C8D)
        ok = (version, op, flags, size) == (2, 1, 17, len(data) - 16) and binascii.crc32(check) == crc
        key = json.loads(data[16:])["params"]["rsa_key"]
        load_pem_public_key(key.encode())  # raises if PHP sent a bad key
        if not ok:
            print("bad TDP probe", file=sys.stderr, flush=True)
            continue
        reply = {"error_code": 0, "result": {
            "device_id": "x", "device_type": "SMART.TAPOPLUG", "device_model": model, "ip": "127.0.0.1",
            "mac": mac, "mgt_encrypt_schm": {"is_support_https": False, "encrypt_type": enc,
                                                             "http_port": 80, "lv": 2}}}
        s.sendto(b"\x02\x00\x00\x01" + b"\x00" * 12 + json.dumps(reply).encode(), addr)


class TpapHttp(BaseHTTPRequestHandler):
    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        body = b"<html><body><center>200 OK</center></body></html>"
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


threading.Thread(target=legacy, args=(int(sys.argv[1]),), daemon=True).start()
if len(sys.argv) >= 5:
    threading.Thread(target=tdp, args=(int(sys.argv[3]), "TPAP", "P400M(US)", "AA-BB-CC-00-00-03"), daemon=True).start()
    threading.Thread(target=lambda: HTTPServer(("127.0.0.1", int(sys.argv[4])), TpapHttp).serve_forever(),
                     daemon=True).start()
tdp(int(sys.argv[2]))
