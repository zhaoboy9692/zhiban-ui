#!/usr/bin/env python3
"""
Send a push notification to Zhiban 1X HTTP :9002/notify.
Usage:
  python3 send_notify.py 192.168.1.50 "标题" "正文内容"
"""

import json
import sys
import urllib.request


def main():
    if len(sys.argv) < 4:
        print("Usage: python3 send_notify.py <robot_ip> <title> <body>")
        sys.exit(1)

    ip, title, body = sys.argv[1], sys.argv[2], sys.argv[3]
    url = f"http://{ip}:9002/notify"
    data = json.dumps({"title": title, "body": body}, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        headers={"Content-Type": "application/json; charset=utf-8"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=5) as resp:
        print(f"HTTP {resp.status}: {resp.read().decode('utf-8', errors='replace')}")


if __name__ == "__main__":
    main()
