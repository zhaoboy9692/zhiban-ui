#!/usr/bin/env python3
"""
Reliable xwebd HTTP + Telnet/LAN-HTTP file transfer bridge to Zhiban 1X.
"""

import base64
import functools
import http.server
import io
import json
import os
import shlex
import socket
import socketserver
import subprocess
import tempfile
import threading
import time
import urllib.parse
import urllib.request

from PIL import Image, ImageOps


class _QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass


class RobotBridge:
    def __init__(self, robot_ip="192.168.1.50", xwebd_port=8080, telnet_port=23):
        self.robot_ip = robot_ip
        self.xwebd_port = xwebd_port
        self.telnet_port = telnet_port
        self._lock = threading.Lock()

    def get_lan_ip(self):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.connect((self.robot_ip, self.telnet_port))
            return s.getsockname()[0]
        except Exception:
            return "127.0.0.1"
        finally:
            s.close()

    def xwebd_request(self, method, path, data=None, timeout=5):
        url = f"http://{self.robot_ip}:{self.xwebd_port}{path}"
        body = None
        headers = {}
        if data is not None:
            body = json.dumps(data, separators=(",", ":")).encode("utf-8")
            headers = {"Content-Type": "application/json"}
        req = urllib.request.Request(url, data=body, method=method, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                raw = r.read().decode("utf-8", errors="replace")
                try:
                    return json.loads(raw)
                except Exception:
                    return {"raw": raw}
        except Exception as e:
            return {"error": str(e)}

    def telnet_run(self, cmd, timeout=12):
        with self._lock:
            s = socket.create_connection((self.robot_ip, self.telnet_port), timeout=timeout)
            s.settimeout(1.5)
            buf = b""
            try:
                while True:
                    chunk = s.recv(4096)
                    if not chunk:
                        break
                    buf += chunk
                    if b"# " in buf:
                        break
            except socket.timeout:
                pass

            wrapped = (
                'printf "__ZB_%s__\\n" "BEGIN"; '
                + cmd
                + '; printf "\\n__ZB_CMD_%s:%d\\n" "DONE__" $?\n'
            )
            s.sendall(wrapped.encode("utf-8"))
            out = b""
            deadline = time.time() + timeout
            while time.time() < deadline:
                try:
                    chunk = s.recv(4096)
                    if not chunk:
                        break
                    out += chunk
                    if b"__ZB_CMD_DONE__:" in out and (
                        b"\n__ZB_BEGIN__\r\n" in out or b"\n__ZB_BEGIN__\n" in out
                    ):
                        break
                except socket.timeout:
                    continue
            s.close()
            text = out.decode("utf-8", errors="replace").replace("\r\n", "\n")
            lines = text.splitlines()
            in_body = False
            cleaned = []
            for ln in lines:
                if not in_body:
                    if ln.strip() == "__ZB_BEGIN__":
                        in_body = True
                    continue
                if "__ZB_CMD_DONE__:" in ln:
                    prefix = ln.split("__ZB_CMD_DONE__:", 1)[0]
                    if prefix:
                        cleaned.append(prefix)
                    break
                cleaned.append(ln)
            return "\n".join(cleaned)

    def read_remote_text(self, remote_path):
        qpath = shlex.quote(remote_path)
        raw_hex = self.telnet_run(
            f'[ -f {qpath} ] && hexdump -v -e \'/1 "%02X"\' {qpath}',
            timeout=10,
        )
        hex_clean = "".join(ch for ch in raw_hex if ch in "0123456789abcdefABCDEF")
        if not hex_clean:
            return ""
        try:
            data = bytes.fromhex(hex_clean)
            return data.decode("utf-8", errors="replace")
        except Exception:
            return ""

    def upload_bytes(self, raw_bytes: bytes, remote_path: str):
        remote_dir = os.path.dirname(remote_path)
        lan_ip = self.get_lan_ip()
        with tempfile.TemporaryDirectory() as tmpdir:
            fname = "payload.bin"
            with open(os.path.join(tmpdir, fname), "wb") as wf:
                wf.write(raw_bytes)
            handler = functools.partial(_QuietHandler, directory=tmpdir)
            httpd = socketserver.TCPServer(("0.0.0.0", 0), handler)
            port = httpd.server_address[1]
            t = threading.Thread(target=httpd.serve_forever, daemon=True)
            t.start()
            try:
                qdir = shlex.quote(remote_dir)
                qdst = shlex.quote(remote_path)
                qtmp = shlex.quote(remote_path + ".tmp")
                cmd = (
                    f"mkdir -p {qdir} && "
                    f"wget -O {qtmp} http://{lan_ip}:{port}/{fname} && "
                    f"mv -f {qtmp} {qdst} && sync"
                )
                self.telnet_run(cmd, timeout=25)
            finally:
                httpd.shutdown()
                httpd.server_close()

    def pull_file(self, remote_path: str, local_path: str, timeout=90):
        lan_ip = self.get_lan_ip()
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("0.0.0.0", 0))
        port = srv.getsockname()[1]
        srv.listen(1)
        srv.settimeout(float(timeout))

        received = [0]
        err_holder = [None]

        def accept_fn():
            try:
                c, _ = srv.accept()
                c.settimeout(20.0)
                with open(local_path, "wb") as wf:
                    while True:
                        chunk = c.recv(65536)
                        if not chunk:
                            break
                        wf.write(chunk)
                        received[0] += len(chunk)
                c.close()
            except Exception as e:
                err_holder[0] = e
            finally:
                try:
                    srv.close()
                except Exception:
                    pass

        t = threading.Thread(target=accept_fn, daemon=True)
        t.start()
        try:
            qpath = shlex.quote(remote_path)
            cmd = f"[ -f {qpath} ] && nc {lan_ip} {port} < {qpath}"
            self.telnet_run(cmd, timeout=timeout)
            t.join(timeout=timeout)
        finally:
            try:
                srv.close()
            except Exception:
                pass

        if err_holder[0]:
            raise RuntimeError(f"拉取文件失败: {err_holder[0]}")
        if received[0] <= 0:
            raise RuntimeError(f"未读取到文件或传输超时: {remote_path}")
        return received[0]

    def upload_file(self, local_path: str, remote_path: str, timeout=120):
        remote_dir = os.path.dirname(remote_path)
        lan_ip = self.get_lan_ip()
        with tempfile.TemporaryDirectory() as tmpdir:
            fname = "payload.bin"
            os.link(local_path, os.path.join(tmpdir, fname)) if os.stat(local_path).st_dev == os.stat(tmpdir).st_dev else None
            if not os.path.exists(os.path.join(tmpdir, fname)):
                import shutil
                shutil.copyfile(local_path, os.path.join(tmpdir, fname))
            handler = functools.partial(_QuietHandler, directory=tmpdir)
            httpd = socketserver.TCPServer(("0.0.0.0", 0), handler)
            port = httpd.server_address[1]
            t = threading.Thread(target=httpd.serve_forever, daemon=True)
            t.start()
            try:
                qdir = shlex.quote(remote_dir)
                qdst = shlex.quote(remote_path)
                qtmp = shlex.quote(remote_path + ".tmp")
                cmd = (
                    f"mkdir -p {qdir} && "
                    f"wget -O {qtmp} http://{lan_ip}:{port}/{fname} && "
                    f"mv -f {qtmp} {qdst} && sync"
                )
                self.telnet_run(cmd, timeout=timeout)
            finally:
                httpd.shutdown()
                httpd.server_close()

    def write_remote_text(self, remote_path: str, text: str):
        self.upload_bytes(text.encode("utf-8"), remote_path)

    def delete_remote_file(self, remote_path: str):
        # Safety check: restrict deletion to user storage
        if not (remote_path.startswith("/mnt/udisk/") or remote_path.startswith("/mnt/card/")):
            raise ValueError("仅允许删除 /mnt/udisk/ 或 /mnt/card/ 下的文件")
        self.telnet_run(f"rm -f {shlex.quote(remote_path)} && sync", timeout=8)

    def list_dir(self, remote_dir="/mnt/udisk"):
        qdir = shlex.quote(remote_dir)
        out = self.telnet_run(
            f"ls -la {qdir} 2>/dev/null | awk 'NR>1 {{print $1\"|\"$5\"|\"$9}}'",
            timeout=8,
        )
        items = []
        for ln in out.splitlines():
            ln = ln.strip()
            if "|" not in ln:
                continue
            parts = ln.split("|", 2)
            if len(parts) < 3:
                continue
            mode, sz, name = parts[0], parts[1], parts[2]
            if name in ("", ".", ".."):
                continue
            is_dir = mode.startswith("d")
            try:
                sz_i = int(sz)
            except Exception:
                sz_i = 0
            items.append({
                "name": name,
                "path": f"{remote_dir.rstrip('/')}/{name}",
                "is_dir": is_dir,
                "size": sz_i,
            })
        items.sort(key=lambda x: (not x["is_dir"], x["name"].lower()))
        return items

    def get_overview(self):
        sys_info = self.xwebd_request("GET", "/api/system")
        asst_status = self.xwebd_request("GET", "/api/assistant/status")
        asst_cfg = self.xwebd_request("GET", "/api/assistant/config")
        # Quick df + battery + pids
        diag = self.telnet_run(
            "cat /sys/class/power_supply/battery/capacity 2>/dev/null; "
            "echo '---'; df -m /mnt/udisk | tail -n 1; "
            "echo '---'; pidof zhiban_ui sair xwebd",
            timeout=8,
        )
        lines = [ln.strip() for ln in diag.splitlines() if ln.strip()]
        bat = "--"
        disk_info = ""
        pids = ""
        sec = 0
        for ln in lines:
            if ln == "---":
                sec += 1
                continue
            if sec == 0 and bat == "--":
                bat = ln
            elif sec == 1:
                disk_info = ln
            elif sec == 2:
                pids = ln
        return {
            "robot_ip": self.robot_ip,
            "mac_ip": self.get_lan_ip(),
            "system": sys_info,
            "assistant_status": asst_status,
            "assistant_config": asst_cfg,
            "battery_pct": bat,
            "udisk_df": disk_info,
            "pids": pids,
        }

    def send_notify(self, title: str, body: str):
        url = f"http://{self.robot_ip}:9002/notify"
        data = json.dumps({"title": title, "body": body}, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(
            url, data=data, headers={"Content-Type": "application/json; charset=utf-8"}, method="POST"
        )
        with urllib.request.urlopen(req, timeout=4) as r:
            return r.read().decode("utf-8", errors="replace")


def normalize_txt_to_utf8(raw_bytes: bytes) -> str:
    for enc in ("utf-8-sig", "utf-8", "gb18030", "gbk"):
        try:
            return raw_bytes.decode(enc)
        except Exception:
            continue
    return raw_bytes.decode("utf-8", errors="replace")


def optimize_photo_for_robot(raw_bytes: bytes) -> bytes:
    img = Image.open(io.BytesIO(raw_bytes))
    img = ImageOps.exif_transpose(img).convert("RGB")
    img.thumbnail((800, 480), Image.Resampling.LANCZOS)
    out = io.BytesIO()
    img.save(out, format="JPEG", quality=88, optimize=True)
    return out.getvalue()


def transcode_video_to_mpg(in_path: str, out_path: str):
    base_cmd = [
        "ffmpeg", "-y", "-i", in_path,
        "-f", "mpeg",
        "-c:v", "mpeg1video",
        "-vf", "scale=320:176:force_original_aspect_ratio=decrease,pad=320:176:(ow-iw)/2:(oh-ih)/2:black",
        "-r", "24",
        "-b:v", "420k", "-maxrate", "600k", "-bufsize", "1000k", "-bf", "0",
    ]
    with_audio = base_cmd + ["-c:a", "mp2", "-ar", "32000", "-ac", "1", "-b:a", "64k", out_path]
    p = subprocess.run(with_audio, capture_output=True, timeout=180)
    if p.returncode != 0 or not os.path.isfile(out_path) or os.path.getsize(out_path) < 1024:
        no_audio = base_cmd + ["-an", out_path]
        subprocess.run(no_audio, capture_output=True, check=True, timeout=180)


_VIDEO_CONV_LOCK = threading.Lock()


def convert_remote_video(bridge: RobotBridge, remote_path: str):
    if not remote_path or not (remote_path.startswith("/mnt/card/") or remote_path.startswith("/mnt/udisk/")):
        raise ValueError("仅支持转换 /mnt/card/ 或 /mnt/udisk/ 下的视频")
    stem = os.path.splitext(os.path.basename(remote_path))[0]
    dst_dir = os.path.join(os.path.dirname(remote_path), ".zb_mpg")
    dst_mpg = os.path.join(dst_dir, stem + ".mpg")

    with _VIDEO_CONV_LOCK:
        chk = bridge.telnet_run(f"[ -s {shlex.quote(dst_mpg)} ] && echo EXISTS", timeout=8)
        if "EXISTS" in chk:
            return {"ok": True, "cached": True, "mpg_path": dst_mpg}

        with tempfile.TemporaryDirectory() as tmpdir:
            ext = os.path.splitext(remote_path)[1] or ".mp4"
            in_local = os.path.join(tmpdir, "input" + ext)
            out_local = os.path.join(tmpdir, "output.mpg")
            bridge.pull_file(remote_path, in_local, timeout=90)
            transcode_video_to_mpg(in_local, out_local)
            bridge.upload_file(out_local, dst_mpg, timeout=120)
            sz = os.path.getsize(out_local)
            return {"ok": True, "cached": False, "mpg_path": dst_mpg, "size": sz}


def transcode_video_to_rgb565(raw_bytes: bytes) -> bytes:
    with tempfile.NamedTemporaryFile(suffix=".mp4", delete=False) as tf_in:
        tf_in.write(raw_bytes)
        in_path = tf_in.name
    out_path = in_path + ".rgb565"
    try:
        # Cap at 20s and 12fps so 56MB NAND holds smooth clips nicely
        subprocess.run(
            [
                "ffmpeg", "-y", "-i", in_path, "-t", "25",
                "-vf", "scale=320:180:force_original_aspect_ratio=decrease,pad=320:180:(ow-iw)/2:(oh-ih)/2,fps=15",
                "-pix_fmt", "rgb565le", "-f", "rawvideo", out_path,
            ],
            capture_output=True,
            check=True,
            timeout=45,
        )
        with open(out_path, "rb") as rf:
            return rf.read()
    finally:
        for p in (in_path, out_path):
            if os.path.exists(p):
                os.unlink(p)
