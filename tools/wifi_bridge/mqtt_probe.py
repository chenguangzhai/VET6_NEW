#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""MQTT 3.1.1 验证客户端（纯标准库）：官方实验13 平台（113.249.110.7:1883）。

   角色分工：
   - 板子（GATEWAY + CLOUD_VIA_WIFI=1）用设备凭证 admin/admin123、
     clientId S&ZNWLSXYJPT01&152&12 连接；
   - 本探针用平台前端的 web 凭证（clientId 以 web- 开头）。凭证**不写进仓库**：
     运行前设环境变量 PLATFORM_MQTT_USER / PLATFORM_MQTT_PWD（从平台前端 app.js 里取）；
     订阅官方上行 Topic 收属性数组，并向官方下行 Topic 发一条 led=50 命令。
   官方上下行格式都是 JSON 数组：[{"id":"led","value":"50"}]（id/value 都是字符串）。

   流程：
   1) 订阅 /152/ZNWLSXYJPT01/property/post
   2) 下发 [{"id":"led","value":"50"}] 到 /152/ZNWLSXYJPT01/function/get
   3) 板子执行 PWM 调光后回传状态 → 应收到含 {"id":"led","value":"50"} 的数组
   不注入节点数据（网关无 LoRa 节点时没有缓存数据），只验证下行→状态回传闭环。
"""
import json
import os
import random
import socket
import struct
import sys
import time

HOST = "113.249.110.7"
PORT = 1883
CLIENT = "web-probe-" + format(random.getrandbits(32), "x")   # 平台 web 客户端风格
USER = os.environ.get("PLATFORM_MQTT_USER", "your-web-user")       # 平台前端 web 凭证，不入库
PWD = os.environ.get("PLATFORM_MQTT_PWD", "your-web-password")     # 平台前端 web 凭证，不入库
PUB = "/152/ZNWLSXYJPT01/property/post"      # 设备上行（板子发布 → 我们订阅）
SUB = "/152/ZNWLSXYJPT01/function/get"       # 设备下行（我们发布 → 板子订阅）


def enc_len(n):
    out = b""
    while True:
        b = n % 128
        n //= 128
        out += bytes([b | 0x80]) if n else bytes([b])
        if not n:
            return out


def s(v):
    b = v.encode()
    return struct.pack("!H", len(b)) + b


def build_connect():
    body = b"\x00\x04MQTT\x04\xc2" + struct.pack("!H", 60) + s(CLIENT) + s(USER) + s(PWD)
    return b"\x10" + enc_len(len(body)) + body


def build_subscribe(topic):
    body = struct.pack("!H", 1) + s(topic) + b"\x00"
    return b"\x82" + enc_len(len(body)) + body


def build_publish(topic, payload):
    body = s(topic) + payload.encode()
    return b"\x30" + enc_len(len(body)) + body


def read_packet(sock, timeout=1.0):
    sock.settimeout(timeout)
    h = sock.recv(1)
    if not h:
        return None, None
    mult, n = 1, 0
    while True:
        b = sock.recv(1)
        if not b:
            return None, None
        n += (b[0] & 0x7F) * mult
        if not (b[0] & 0x80):
            break
        mult *= 128
    data = b""
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            return None, None
        data += chunk
    return h[0], data


def main():
    sock = socket.create_connection((HOST, PORT), timeout=10)
    sock.sendall(build_connect())
    h, d = read_packet(sock, 5)
    rc = d[1] if (d and len(d) > 1) else "?"
    print("CONNACK type=0x%02x rc=%s client=%s" % (h, rc, CLIENT), flush=True)
    if rc != 0:
        sock.close()
        print("RESULT: FAIL (web creds rejected)")
        return 1
    sock.sendall(build_subscribe(PUB))
    h, d = read_packet(sock, 5)
    print("SUBACK type=0x%02x" % (h or 0), flush=True)

    # 等一小会儿让订阅生效，然后下发官方数组格式的 led=50 命令
    time.sleep(0.5)
    cmd = '[{"id":"led","value":"50"}]'
    sock.sendall(build_publish(SUB, cmd))
    print("DOWNLINK -> %s : %s" % (SUB, cmd), flush=True)

    msgs = []
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        try:
            h, d = read_packet(sock, 1)
        except socket.timeout:
            continue
        if h is None:
            break
        if (h & 0xF0) == 0x30:
            tn = (d[0] << 8) | d[1]
            topic = d[2:2 + tn].decode(errors="replace")
            payload = d[2 + tn:].decode(errors="replace")
            print("UPLINK <- %s : %s" % (topic, payload), flush=True)
            msgs.append(payload)

    sock.close()
    ok = False
    for p in msgs:
        try:
            arr = json.loads(p)
        except Exception:
            continue
        if isinstance(arr, list) and any(
            isinstance(x, dict) and x.get("id") == "led" and str(x.get("value")) == "50"
            for x in arr
        ):
            ok = True
            break
    print("RESULT: " + ("PASS" if ok else "FAIL"), flush=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
