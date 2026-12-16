#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
WiFi 上下行测试桥 —— PC 端脚本（ZET6 + ESP-12F，TEST_WIFI_BRIDGE=1）

用法（PC 先连上板子 ESP-12F 的热点 VET6_WIFI_TEST / 12345678）：
    python tools\\wifi_bridge\\wifi_test.py --role gateway
    python tools\\wifi_bridge\\wifi_test.py --role node1
    python tools\\wifi_bridge\\wifi_test.py --role node2

默认连接 192.168.4.1:8080（ESP8266 SoftAP 默认地址 + CompetitionConfig.h 的 ESP12_TCP_PORT）。
脚本只使用 Python 标准库，不参与固件编译；把板子发来的 JSON 当作无线电报文，
逐条打印并做 PASS/FAIL 断言，全部通过退出码 0，否则退出码 1。

测试桥约定（见 User/role.c 中 TEST_WIFI_BRIDGE 分支）：
  - 板 → PC：NODE1/NODE2 的上行 JSON，或 GATEWAY 的 [{"id":..,"value":..}] 属性数组 / {"cmd":"motor",..} 转发帧；
  - PC → 板：GATEWAY 平台下行统一用官方数组 [{"id":"led","value":"50"}]；
              NODE2 电机命令用 {"cmd":"motor","value":"2"}；
              给 GATEWAY 模拟节点上报发送 {"Temp":"25.2",...} / {"motor":"0"}。
"""

import argparse
import json
import socket
import sys
import time


def out(text: str) -> None:
    print(text, flush=True)


class JsonStream:
    """把 TCP 字节流拆成一个个完整 JSON（不要求板端加换行）。"""

    def __init__(self) -> None:
        self.buf = ""
        self.decoder = json.JSONDecoder()

    def feed(self, data: bytes):
        self.buf += data.decode("utf-8", errors="replace")
        msgs = []
        while True:
            self.buf = self.buf.lstrip()
            if not self.buf:
                break
            try:
                obj, end = self.decoder.raw_decode(self.buf)
            except json.JSONDecodeError:
                break  # 半包，等下一次 recv
            msgs.append(obj)
            self.buf = self.buf[end:]
        return msgs


class BridgeClient:
    def __init__(self, host: str, port: int, connect_timeout: float = 20.0) -> None:
        self.host = host
        self.port = port
        self.sock = None
        self.stream = JsonStream()
        self.seen = []
        self._connect(connect_timeout)

    def _connect(self, timeout: float) -> None:
        deadline = time.monotonic() + timeout
        last_err = None
        while time.monotonic() < deadline:
            try:
                self.sock = socket.create_connection((self.host, self.port), timeout=1.0)
                self.sock.settimeout(0.5)
                out(f"[PC] 已连接 {self.host}:{self.port}")
                return
            except OSError as e:
                last_err = e
                time.sleep(0.5)
        raise RuntimeError(f"连接 {self.host}:{self.port} 失败（{timeout:.0f}s）：{last_err}")

    def close(self) -> None:
        if self.sock is not None:
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None

    def send(self, obj) -> None:
        if isinstance(obj, str):
            text = obj
        else:
            text = json.dumps(obj, ensure_ascii=False, separators=(",", ":"))
        out(f"[PC->board] {text}")
        self.sock.sendall(text.encode("utf-8"))

    def pump_until(self, predicate, timeout: float, desc: str):
        """等一条满足 predicate 的报文；期间收到的所有报文都打印并缓存。"""
        deadline = time.monotonic() + timeout
        checked = 0
        while True:
            while checked < len(self.seen):
                msg = self.seen[checked]
                checked += 1
                if predicate(msg):
                    return msg
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f"{desc} 超时（{timeout:.0f}s）；已收到 {len(self.seen)} 条报文")
            self.sock.settimeout(min(0.5, remaining))
            try:
                data = self.sock.recv(4096)
            except socket.timeout:
                continue
            except ConnectionResetError as e:
                raise RuntimeError("连接被对端关闭") from e
            if not data:
                raise RuntimeError("对端关闭了 TCP 连接")
            for msg in self.stream.feed(data):
                out(f"[board->PC] {json.dumps(msg, ensure_ascii=False)}")
                self.seen.append(msg)


def is_property_array(msg, expect_ids):
    """msg 是官方属性数组 [{"id":..,"value":..}] 且包含期望的 id 集合/值。"""
    if not isinstance(msg, list):
        return False
    got = {}
    for item in msg:
        if isinstance(item, dict) and "id" in item and "value" in item:
            got[str(item["id"])] = str(item["value"])
    for key, value in expect_ids.items():
        if got.get(key) != value:
            return False
    return True


def is_motor_dict(msg, value):
    return isinstance(msg, dict) and str(msg.get("motor", "")) == str(value)


def is_cmd_motor_dict(msg, value):
    return (isinstance(msg, dict) and msg.get("cmd") == "motor"
            and str(msg.get("value", "")) == str(value))


def is_node1_json(msg):
    return (isinstance(msg, dict)
            and all(k in msg for k in ("Temp", "Hum", "ILL", "SMOKE")))


def run_gateway(c: BridgeClient, args) -> int:
    fails = 0

    def step(desc, fn):
        nonlocal fails
        try:
            fn()
            out(f"PASS  {desc}")
        except Exception as e:  # noqa: BLE001 - 测试脚本要汇总失败继续跑
            fails += 1
            out(f"FAIL  {desc}: {e}")

    def send_and_check(payload, pred, desc, timeout=None):
        c.send(payload)
        return c.pump_until(pred, timeout or args.timeout, desc)

    # 1) PC 模拟 NODE1：发节点 JSON → 网关组属性数组经 WiFi 发布回来
    step("gateway 上行: 模拟 NODE1 节点 JSON → 属性数组",
         lambda: send_and_check(
             {"Temp": "25.2", "Hum": "60.0", "ILL": "520", "SMOKE": "100"},
             lambda m: is_property_array(m, {"Temp": "25.2", "Hum": "60.0",
                                             "ILL": "520", "SMOKE": "100"}),
             "等 Temp/Hum/ILL/SMOKE 属性数组"))

    # 2) PC 模拟 NODE2：发状态 JSON → 网关转成 motor 属性
    step("gateway 上行: 模拟 NODE2 状态 {\"motor\":\"0\"} → 属性数组",
         lambda: send_and_check(
             {"motor": "0"},
             lambda m: is_property_array(m, {"motor": "0"}),
             "等 motor 属性数组"))

    # 3) PC 模拟平台：led 下行 → 本地 PWM 调光 → 状态回传
    step("gateway 下行: led=50 → 状态回传 [{\"id\":\"led\",\"value\":\"50\"}]",
         lambda: send_and_check(
             [{"id": "led", "value": "50"}],
             lambda m: is_property_array(m, {"led": "50"}),
             "等 led=50 状态回传"))

    # 4) PC 模拟平台：motor 下行 → 网关转发 {"cmd":"motor","value":"0"} 回 PC
    step("gateway 下行: motor=0 → 转发 {\"cmd\":\"motor\",\"value\":\"0\"}",
         lambda: send_and_check(
             [{"id": "motor", "value": "0"}],
             lambda m: is_cmd_motor_dict(m, "0"),
             "等 motor 转发帧"))

    # 5) 可选：com0 继电器下行（需要继电器/485 才有真实动作；这里只验状态回传）
    if args.with_com0:
        step("gateway 下行: com0=1 → 状态回传（可选，需继电器硬件）",
             lambda: send_and_check(
                 [{"id": "com0", "value": "1"}],
                 lambda m: is_property_array(m, {"com0": "1"}),
                 "等 com0=1 状态回传"))

    return 0 if fails == 0 else 1


def run_node1(c: BridgeClient, args) -> int:
    try:
        msg = c.pump_until(is_node1_json, args.timeout,
                           "等 NODE1 周期上报 Temp/Hum/ILL/SMOKE")
    except Exception as e:  # noqa: BLE001
        out(f"FAIL  node1 上行: {e}")
        return 1
    out(f"PASS  node1 上行: 收到 {json.dumps(msg, ensure_ascii=False)}")
    return 0


def run_node2(c: BridgeClient, args) -> int:
    # 先收一条状态（上电默认 HOME=0 / 或已有状态），证明上行通道；
    # 再发急停 value=2：ServoMotor_Stop() 会把状态立刻置 FAULT=2，随后应收到 {"motor":"2"}，
    # 这样能确认 PC 下行真的进了 Role_OnLoRaRx → ServoMotor_HandleValue。
    try:
        first = c.pump_until(lambda m: isinstance(m, dict) and "motor" in m,
                             args.timeout, "等 NODE2 状态上行 {\"motor\":...}")
        out(f"PASS  node2 上行: 收到 {json.dumps(first, ensure_ascii=False)}")
    except Exception as e:  # noqa: BLE001
        out(f"FAIL  node2 上行: {e}")
        return 1

    try:
        c.send({"cmd": "motor", "value": "2"})
        msg = c.pump_until(lambda m: is_motor_dict(m, "2"), args.timeout,
                           "发 motor=2 后等 {\"motor\":\"2\"}")
        out(f"PASS  node2 下行: 发送 motor=2 后收到 {json.dumps(msg, ensure_ascii=False)}")
    except Exception as e:  # noqa: BLE001
        out(f"FAIL  node2 下行: {e}")
        return 1
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description="WiFi 上下行测试桥 PC 端（ZET6 + ESP-12F，TEST_WIFI_BRIDGE=1）")
    parser.add_argument("--role", choices=("gateway", "node1", "node2"), required=True,
                        help="被测板烧的角色：gateway / node1 / node2")
    parser.add_argument("--host", default="192.168.4.1",
                        help="ESP-12F AP 地址（默认 192.168.4.1）")
    parser.add_argument("--port", type=int, default=8080,
                        help="ESP-12F TCP 端口（默认 8080）")
    parser.add_argument("--timeout", type=float, default=15.0,
                        help="每条断言等待秒数（默认 15）")
    parser.add_argument("--with-com0", action="store_true",
                        help="gateway 额外测 com0 继电器状态回传（需要继电器/485 才有真实动作）")
    args = parser.parse_args()

    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:  # noqa: BLE001
        pass

    out(f"== WiFi 测试桥 PC 端：role={args.role} target={args.host}:{args.port} ==")
    out("请确认 PC 已连接板子热点 VET6_WIFI_TEST（密码 12345678），板子已烧 TEST_WIFI_BRIDGE=1 固件。")

    c = None
    rc = 1
    try:
        c = BridgeClient(args.host, args.port)
        time.sleep(0.5)  # 让 ESP-12F 收到 TCP CONNECT 后进 READY
        if args.role == "gateway":
            rc = run_gateway(c, args)
        elif args.role == "node1":
            rc = run_node1(c, args)
        else:
            rc = run_node2(c, args)
    except Exception as e:  # noqa: BLE001
        out(f"ERROR: {e}")
        rc = 1
    finally:
        if c is not None:
            c.close()

    out("RESULT: " + ("PASS" if rc == 0 else "FAIL"))
    return rc


if __name__ == "__main__":
    sys.exit(main())
