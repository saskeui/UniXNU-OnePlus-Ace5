#!/usr/bin/env python3
"""Host companion for OnePlus Ace 5 (giulia) USB CDC-NCM 1.0 480 Mbps Ethernet.

Supports Windows 10/11 (inbox UsbNcm.sys), Linux (cdc_ncm), and macOS:
  - detect: locate composite VID 1209 / PID 0002 adapter (MAC 02:47:49:55:4c:02)
            and companion CDC-ACM serial port, reporting LinkSpeed (480 Mbps)
  - setup:  assign static IPv4 (default 10.77.0.1/24) on host adapter and
            optionally enable Ace 5 in-kernel ARP/ICMP responder (10.77.0.2)
            plus run usb.ncm.txtest + usb.ncm.status over COMx
  - ping:   verify bidirectional ICMPv4 Echo latency & 0% loss against 10.77.0.2
  - bench:  measure bidirectional ICMP burst latency or raw TCP stream Mbps
"""
from __future__ import annotations

import argparse
import json
import os
import platform
import re
import socket
import subprocess
import sys
import time
from typing import Any

HOST_MAC_HEX = "024749554C02"
HOST_MAC_COLON = "02:47:49:55:4c:02"
HOST_MAC_DASH = "02-47-49-55-4C-02"
DEV_MAC_COLON = "02:47:49:55:4c:01"
DEFAULT_HOST_IP = "10.77.0.1"
DEFAULT_PREFIX = 24
DEFAULT_DEVICE_IP = "10.77.0.2"
COMPOSITE_VID = 0x1209
COMPOSITE_PID = 0x0002
DEFAULT_SERIAL = "ACE5DBG001"


def normalize_mac(mac: str) -> str:
    return re.sub(r"[^0-9A-Fa-f]", "", mac or "").upper()


def validate_ipv4(ip: str) -> str:
    parts = ip.strip().split(".")
    if len(parts) != 4:
        raise ValueError(f"Invalid IPv4 address: {ip!r}")
    vals = []
    for p in parts:
        if not re.fullmatch(r"[0-9]{1,3}", p) or (len(p) > 1 and p.startswith("0")):
            raise ValueError(f"Invalid IPv4 octet: {p!r}")
        v = int(p)
        if not 0 <= v <= 255:
            raise ValueError(f"IPv4 octet out of range: {v}")
        vals.append(v)
    if vals[0] in (0, 127) or vals[0] >= 224:
        raise ValueError(f"Unsupported unicast IPv4 address: {ip!r}")
    return ".".join(str(v) for v in vals)


def parse_ncm_status_line(line: str) -> dict[str, Any] | None:
    """Parse a `GIULIA NCM: key=value ...` line into typed fields."""
    m = re.search(r"GIULIA NCM:\s+(.+)", line)
    if not m:
        return None
    out: dict[str, Any] = {}
    for tok in m.group(1).strip().split():
        if "=" not in tok:
            continue
        k, v = tok.split("=", 1)
        if re.fullmatch(r"[0-9]+", v):
            out[k] = int(v)
        else:
            out[k] = v
    return out or None


def parse_windows_adapters_json(raw: str) -> list[dict[str, Any]]:
    """Parse PowerShell `Get-NetAdapter | ConvertTo-Json` output."""
    text = (raw or "").strip()
    if not text:
        return []
    data = json.loads(text)
    if isinstance(data, dict):
        data = [data]
    result = []
    for row in data:
        if not isinstance(row, dict):
            continue
        result.append({
            "name": str(row.get("Name", "")),
            "description": str(row.get("InterfaceDescription", "")),
            "status": str(row.get("Status", "")),
            "link_speed": str(row.get("LinkSpeed", "")),
            "mac": str(row.get("MacAddress", "")),
            "if_index": int(row.get("ifIndex", 0) or 0),
        })
    return result


def select_ncm_adapter(adapters: list[dict[str, Any]]) -> dict[str, Any] | None:
    for a in adapters:
        if normalize_mac(a.get("mac", "")) == HOST_MAC_HEX:
            return a
    for a in adapters:
        desc = a.get("description", "").lower()
        if "giulia lab" in desc or "ace 5 xnu" in desc:
            return a
    return None


def parse_link_speed_bps(text: str) -> int:
    """Convert strings like '480 Mbps', '1 Gbps', '0 bps', '480000000' to bps."""
    s = (text or "").strip()
    m = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)\s*([kKmMgG]?bps)?", s)
    if not m:
        return 0
    val = float(m.group(1))
    unit = (m.group(2) or "bps").lower()
    mult = {"bps": 1, "kbps": 1_000, "mbps": 1_000_000, "gbps": 1_000_000_000}.get(unit, 1)
    return int(round(val * mult))


def parse_ping_output(text: str) -> dict[str, Any]:
    """Parse Windows or Linux/macOS ping output into loss_pct and rtt_ms."""
    loss_pct = 100.0
    m_loss = re.search(r"([0-9]+(?:\.[0-9]+)?)%\s*(?:loss|packet loss|丢失)", text, re.I)
    if m_loss:
        loss_pct = float(m_loss.group(1))
    rtts = [float(x) for x in re.findall(r"(?:time|时间)[=<]\s*([0-9]+(?:\.[0-9]+)?)\s*ms", text, re.I)]
    avg_ms = sum(rtts) / len(rtts) if rtts else None
    min_ms = min(rtts) if rtts else None
    max_ms = max(rtts) if rtts else None
    if avg_ms is None:
        m_lin = re.search(r"=\s*([0-9.]+)/([0-9.]+)/([0-9.]+)/", text)
        if m_lin:
            min_ms, avg_ms, max_ms = float(m_lin.group(1)), float(m_lin.group(2)), float(m_lin.group(3))
    return {
        "loss_pct": loss_pct,
        "samples": len(rtts),
        "min_ms": min_ms,
        "avg_ms": avg_ms,
        "max_ms": max_ms,
    }


def format_ncm_command(cmd: str) -> bytes:
    """Validate and encode a bounded kernel `usb.ncm.*` COM command."""
    s = cmd.strip()
    if len(s) > 63 or not s.startswith("usb.ncm.") or any(ord(c) < 32 or ord(c) > 126 for c in s):
        raise ValueError(f"Unsafe or non-NCM command: {cmd!r}")
    parts = s.split()
    head = parts[0]
    if head in ("usb.ncm.status", "usb.ncm.renotify"):
        if len(parts) != 1:
            raise ValueError(f"{head} takes no arguments")
    elif head in ("usb.ncm.txtest", "usb.ncm.ping", "usb.ncm.probe"):
        if len(parts) == 2:
            if not re.fullmatch(r"[0-9]{1,2}", parts[1]) or not 1 <= int(parts[1]) <= 32:
                raise ValueError("Burst count must be 1..32")
        elif len(parts) != 1:
            raise ValueError(f"Usage: {head} [1..32]")
    elif head == "usb.ncm.ipv4":
        if len(parts) == 2 and parts[1] not in ("on", "off", "0", "1"):
            validate_ipv4(parts[1])
        elif len(parts) > 2:
            raise ValueError("Usage: usb.ncm.ipv4 [on|off|A.B.C.D]")
    else:
        raise ValueError(f"Unknown NCM command: {head!r}")
    return (s + "\n").encode("ascii")


def detect_windows_adapter() -> dict[str, Any] | None:
    ps = "Get-NetAdapter | Select-Object Name,InterfaceDescription,Status,LinkSpeed,MacAddress,ifIndex | ConvertTo-Json -Compress"
    out = subprocess.check_output(
        ["powershell", "-NoProfile", "-Command", ps], text=True, stderr=subprocess.DEVNULL
    )
    return select_ncm_adapter(parse_windows_adapters_json(out))


def detect_linux_adapter() -> dict[str, Any] | None:
    out = subprocess.check_output(["ip", "-o", "link"], text=True, stderr=subprocess.DEVNULL)
    for line in out.splitlines():
        if HOST_MAC_COLON in line.lower():
            m = re.match(r"^\d+:\s+([^:@]+)", line)
            if m:
                name = m.group(1)
                state = "Up" if "LOWER_UP" in line or "state UP" in line else "Down"
                speed = "unknown"
                sp_path = f"/sys/class/net/{name}/speed"
                if os.path.isfile(sp_path):
                    try:
                        val = int(open(sp_path, encoding="utf-8").read().strip())
                        if val > 0:
                            speed = f"{val} Mbps"
                    except (OSError, ValueError):
                        pass
                return {
                    "name": name,
                    "description": "Linux cdc_ncm",
                    "status": state,
                    "link_speed": speed,
                    "mac": HOST_MAC_COLON,
                    "if_index": 0,
                }
    return None


def detect_adapter() -> dict[str, Any] | None:
    sysname = platform.system()
    if sysname == "Windows":
        return detect_windows_adapter()
    if sysname == "Linux":
        return detect_linux_adapter()
    return None


def find_ncm_serial_port() -> str | None:
    try:
        from serial.tools import list_ports  # type: ignore[import-not-found]
    except ImportError:
        return None
    for p in list_ports.comports():
        if p.vid == COMPOSITE_VID and p.pid in (COMPOSITE_PID, 0x0001):
            if not p.serial_number or DEFAULT_SERIAL in p.serial_number:
                return str(p.device)
    return None


def send_serial_commands(port: str, commands: list[str], wait_s: float = 0.6) -> str:
    try:
        import serial  # type: ignore[import-not-found]
    except ImportError as exc:
        raise RuntimeError("pyserial is required for --port COM commands (pip install pyserial)") from exc
    chunks: list[bytes] = []
    with serial.Serial(port, 115200, timeout=0.25, write_timeout=1.0) as ser:
        ser.dtr = True
        time.sleep(0.15)
        ser.reset_input_buffer()
        for cmd in commands:
            ser.write(format_ncm_command(cmd))
            ser.flush()
            deadline = time.monotonic() + wait_s
            while time.monotonic() < deadline:
                data = ser.read(4096)
                if data:
                    chunks.append(data)
                else:
                    time.sleep(0.03)
    return b"".join(chunks).decode("utf-8", errors="replace")


def configure_host_ip(adapter: dict[str, Any], host_ip: str, prefix: int) -> None:
    ip = validate_ipv4(host_ip)
    if not 8 <= prefix <= 30:
        raise ValueError(f"Prefix length must be 8..30, got {prefix}")
    sysname = platform.system()
    if sysname == "Windows":
        idx = adapter["if_index"]
        ps = (
            f"Get-NetIPAddress -InterfaceIndex {idx} -AddressFamily IPv4 -ErrorAction SilentlyContinue | "
            f"Remove-NetIPAddress -Confirm:$false -ErrorAction SilentlyContinue; "
            f"New-NetIPAddress -InterfaceIndex {idx} -IPAddress '{ip}' -PrefixLength {prefix} -PolicyStore ActiveStore | Out-Null"
        )
        subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=True)
    elif sysname == "Linux":
        dev = adapter["name"]
        subprocess.run(["ip", "addr", "replace", f"{ip}/{prefix}", "dev", dev], check=True)
        subprocess.run(["ip", "link", "set", dev, "up"], check=True)
    else:
        raise RuntimeError(f"Automatic IP configuration not implemented for {sysname}")


def run_ping(device_ip: str, count: int, size: int) -> dict[str, Any]:
    ip = validate_ipv4(device_ip)
    if platform.system() == "Windows":
        cmd = ["ping", "-n", str(count), "-l", str(size), "-w", "1000", ip]
    else:
        cmd = ["ping", "-c", str(count), "-s", str(size), "-W", "1", ip]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    parsed = parse_ping_output(proc.stdout + "\n" + proc.stderr)
    parsed["returncode"] = proc.returncode
    parsed["raw"] = proc.stdout
    return parsed


def run_tcp_bench(device_ip: str, port: int, total_bytes: int) -> dict[str, Any]:
    ip = validate_ipv4(device_ip)
    chunk = b"G" * 65536
    sent = 0
    t0 = time.perf_counter()
    with socket.create_connection((ip, port), timeout=5.0) as sock:
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        while sent < total_bytes:
            n = min(len(chunk), total_bytes - sent)
            sock.sendall(chunk[:n])
            sent += n
    elapsed = max(time.perf_counter() - t0, 1e-6)
    mbps = (sent * 8.0) / (elapsed * 1_000_000.0)
    return {"bytes": sent, "seconds": elapsed, "mbps": mbps, "mb_per_s": sent / (elapsed * 1_048_576.0)}


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Ace 5 USB CDC-NCM 480 Mbps Ethernet companion")
    sub = ap.add_subparsers(dest="action", required=True)

    sub.add_parser("detect", help="Detect Ace 5 USB NCM adapter, LinkSpeed, and COM port")

    p_set = sub.add_parser("setup", help="Configure host IPv4 and optionally trigger device responder/txtest")
    p_set.add_argument("--host-ip", default=DEFAULT_HOST_IP)
    p_set.add_argument("--prefix", type=int, default=DEFAULT_PREFIX)
    p_set.add_argument("--device-ip", default=DEFAULT_DEVICE_IP)
    p_set.add_argument("--port", default="AUTO", help="COM port / /dev/ttyACM0, AUTO, or NONE")
    p_set.add_argument("--enable-responder", action="store_true",
                       help="Send usb.ncm.ipv4 <device-ip> + usb.ncm.txtest over COM port")
    p_set.add_argument("--skip-ip", action="store_true", help="Skip host IP assignment")

    p_ping = sub.add_parser("ping", help="Verify bidirectional ICMPv4 echo against device")
    p_ping.add_argument("--device-ip", default=DEFAULT_DEVICE_IP)
    p_ping.add_argument("--count", type=int, default=10)
    p_ping.add_argument("--size", type=int, default=1400)

    p_bench = sub.add_parser("bench", help="Measure latency/throughput over USB CDC-NCM")
    p_bench.add_argument("--device-ip", default=DEFAULT_DEVICE_IP)
    p_bench.add_argument("--mode", choices=("icmp", "tcp"), default="icmp")
    p_bench.add_argument("--port", type=int, default=5201)
    p_bench.add_argument("--bytes", type=int, default=16 * 1024 * 1024)

    args = ap.parse_args(argv)

    if args.action == "detect":
        ad = detect_adapter()
        com = find_ncm_serial_port()
        if not ad:
            print("ERROR: Ace 5 USB CDC-NCM adapter (MAC 02:47:49:55:4c:02) not found.", file=sys.stderr)
            return 1
        bps = parse_link_speed_bps(ad["link_speed"])
        print(json.dumps({"adapter": ad, "link_speed_bps": bps, "serial_port": com}, indent=2, ensure_ascii=False))
        return 0

    if args.action == "setup":
        ad = detect_adapter()
        if not ad:
            print("ERROR: Ace 5 USB CDC-NCM adapter not found.", file=sys.stderr)
            return 1
        print(f"Adapter: {ad['name']} ({ad['description']}) Status={ad['status']} LinkSpeed={ad['link_speed']} MAC={ad['mac']}")
        if not args.skip_ip:
            configure_host_ip(ad, args.host_ip, args.prefix)
            print(f"Configured {args.host_ip}/{args.prefix} on {ad['name']}.")
        if args.port.upper() != "NONE":
            port = find_ncm_serial_port() if args.port.upper() == "AUTO" else args.port
            if port:
                cmds = ["usb.ncm.status"]
                if args.enable_responder:
                    cmds = [f"usb.ncm.ipv4 {validate_ipv4(args.device_ip)}", "usb.ncm.txtest 4", "usb.ncm.status"]
                reply = send_serial_commands(port, cmds)
                for line in reply.splitlines():
                    if "GIULIA NCM" in line:
                        print(line.strip())
        return 0

    if args.action == "ping":
        res = run_ping(args.device_ip, args.count, args.size)
        print(json.dumps({k: v for k, v in res.items() if k != "raw"}, indent=2))
        return 0 if res["returncode"] == 0 and res["loss_pct"] == 0.0 else 1

    if args.action == "bench":
        if args.mode == "icmp":
            summary = []
            for sz in (64, 512, 1400):
                res = run_ping(args.device_ip, 10, sz)
                summary.append({"size": sz, "loss_pct": res["loss_pct"], "min_ms": res["min_ms"],
                                "avg_ms": res["avg_ms"], "max_ms": res["max_ms"]})
            print(json.dumps({"mode": "icmp", "results": summary}, indent=2))
            return 0 if all(r["loss_pct"] == 0.0 for r in summary) else 1
        res = run_tcp_bench(args.device_ip, args.port, args.bytes)
        print(json.dumps({"mode": "tcp", **res}, indent=2))
        return 0

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
