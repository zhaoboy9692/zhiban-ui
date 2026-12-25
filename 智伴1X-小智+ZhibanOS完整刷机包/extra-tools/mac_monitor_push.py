#!/usr/bin/env python3
"""
Push macOS CPU, Memory, Load/Temp estimate, and network status to Zhiban 1X UDP :9001.
Usage:
  python3 mac_monitor_push.py 192.168.1.50 [--once] [--interval 2]
"""

import argparse
import json
import os
import re
import socket
import subprocess
import time


def get_mac_stats():
    host = socket.gethostname().split(".")[0] or "Mac"
    cpu_pct = 0
    mem_pct = 0
    temp_c = 45
    net_s = "Wi-Fi 在线"

    try:
        top_out = subprocess.check_output(
            ["top", "-l", "1", "-n", "0"], text=True, timeout=3
        )
        m = re.search(r"CPU usage:\s*([\d.]+)%\s*user,\s*([\d.]+)%\s*sys", top_out)
        if m:
            cpu_pct = int(float(m.group(1)) + float(m.group(2)) + 0.5)
    except Exception:
        load1 = os.getloadavg()[0]
        cpus = os.cpu_count() or 4
        cpu_pct = min(100, int((load1 / cpus) * 100))

    try:
        total_bytes = int(
            subprocess.check_output(["sysctl", "-n", "hw.memsize"], text=True, timeout=2).strip()
        )
        vm_out = subprocess.check_output(["vm_stat"], text=True, timeout=2)
        psize_m = re.search(r"page size of (\d+) bytes", vm_out)
        psize = int(psize_m.group(1)) if psize_m else 4096

        def pages(key):
            mm = re.search(rf"{key}:\s+(\d+)\.", vm_out)
            return int(mm.group(1)) if mm else 0

        used_pages = pages("Pages active") + pages("Pages wired down") + pages("Pages occupied by compressor")
        used_bytes = used_pages * psize
        mem_pct = max(0, min(100, int((used_bytes * 100) / total_bytes)))
    except Exception:
        pass

    # Approximate thermal telemetry without root entitlements
    load1 = os.getloadavg()[0]
    temp_c = min(95, 38 + int(cpu_pct * 0.45))

    return {
        "host": host[:32],
        "cpu": cpu_pct,
        "mem": mem_pct,
        "temp": temp_c,
        "net": net_s,
        "song": f"Load {load1:.2f} | macOS 实时推送",
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("robot_ip", nargs="?", default="192.168.1.50")
    ap.add_argument("--port", type=int, default=9001)
    ap.add_argument("--interval", type=float, default=2.0)
    ap.add_argument("--once", action="store_true")
    args = ap.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    while True:
        payload = get_mac_stats()
        raw = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        sock.sendto(raw, (args.robot_ip, args.port))
        print(f"Sent -> {args.robot_ip}:{args.port} {payload}")
        if args.once:
            break
        time.sleep(args.interval)


if __name__ == "__main__":
    main()
